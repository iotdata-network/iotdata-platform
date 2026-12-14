
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * IoT Sensor Telemetry Protocol
 * Copyright(C) 2026 Matthew Gream (https://libiotdata.org)
 *
 * app_template_simple_lora_esp32.c
 *
 */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wnested-externs"
#pragma GCC diagnostic ignored "-Wredundant-decls"
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#pragma GCC diagnostic pop

// -----------------------------------------------------------------------------------------------------------------------------------------
// TUNABLE
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef BATTERY_SELFTEST_MS
#define BATTERY_SELFTEST_MS 0
#endif

#ifndef STARTUP_REPORT_GAP_MS
#define STARTUP_REPORT_GAP_MS 300
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// HARDWARE
// -----------------------------------------------------------------------------------------------------------------------------------------

#include "d_platform_esp32.h"
#include "d_common.h"
#include "d_format.h"
#include "d_module_version_esp32.h"
#include "d_firmware_esp32.h"
#include "d_module_datastore_esp32.h"
#include "d_module_filestore_esp32.h"
#include "d_module_otaslot_esp32.h"
#include "d_module_inflate_esp32.h"
#include "d_module_hpatch.h"
#include "d_readings.h"
#include "d_hardware_gpio.h"
#if !defined(PIN_DEVICE_UART_TX) || !defined(PIN_DEVICE_UART_RX) || !defined(PIN_DEVICE_LORA_AUX) || !defined(PIN_DEVICE_LORA_M0) || !defined(PIN_DEVICE_LORA_M1)
#error "must define all of PIN_DEVICE_UART_TX/PIN_DEVICE_UART_RX/PIN_DEVICE_LORA_AUX/PIN_DEVICE_LORA_M0/PIN_DEVICE_LORA_M1"
#endif
#include "d_hardware_uart.h"
#include "d_interface_e22900t22.h"
#ifdef NO_BATTERY_PROBE
#define BATTERY_PROBE 0
#ifndef PIN_BATTERY_EN
#define PIN_BATTERY_EN GPIO_NUM_NC
#endif
#ifndef PIN_BATTERY_ADC
#define PIN_BATTERY_ADC GPIO_NUM_NC
#endif
#else
#define BATTERY_PROBE 1
#if !defined(PIN_BATTERY_EN) || !defined(PIN_BATTERY_ADC)
#error "must define all of PIN_BATTERY_EN/PIN_BATTERY_ADC"
#endif
#endif
#include "d_hardware_adc.h"
#include "d_interface_batt.h"
#include "d_console_esp32.h"

// -----------------------------------------------------------------------------------------------------------------------------------------
// PROTOCOL
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * Strip everything except the encoder for a minimal ESP32 build:
 *   - NO_JSON:     no cJSON dependency
 *   - NO_DUMP:     no dump output
 *   - NO_PRINT:    no print output
 *   - NO_FLOATING: iotdata_float_t = int32_t (value * 100)
 */
#define IOTDATA_NO_JSON
#define IOTDATA_NO_DUMP
#define IOTDATA_NO_PRINT
#define IOTDATA_NO_FLOATING
#include "iotdata_variant.h"
#include "iotdata.h"
#include "iotdata.c"
#include "iotdata_node.h"

// -----------------------------------------------------------------------------------------------------------------------------------------
// PLATFORM
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_DIAGNOSTICS_FLUSH BLACKBOX_FLUSH_MANUAL /* a sleeping node flushes before it sleeps */
#include "iotdata_node_platform.h"

// -----------------------------------------------------------------------------------------------------------------------------------------

static bool _iapp_on_lora_changed(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *was, const iotdata_node_config_info_t *info);
#define IOTDATA_NODE_CONFIG_LORA_NOTIFY _iapp_on_lora_changed
#include "iotdata_node_config_device_e22900t22.h"
static bool _iapp_on_batt_changed(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *was, const iotdata_node_config_info_t *info);
#define IOTDATA_NODE_CONFIG_BATT_NOTIFY _iapp_on_batt_changed
#include "iotdata_node_config_device_batt.h"
#ifndef IOTDATA_NODE_CONFIG_CONTENT_ENABLED
#define IOTDATA_NODE_CONFIG_CONTENT_ENABLED false
#endif
#include "iotdata_node_config_content.h"

#define IOTDATA_NODE_CONFIG_ENTRIES(X) \
    APP_CONFIG_ENTRIES(X) \
    IOTDATA_NODE_CONFIG_ENTRIES_LORA(X) \
    IOTDATA_NODE_CONFIG_ENTRIES_BATT(X) \
    IOTDATA_NODE_CONFIG_ENTRIES_CONTENT(X)

#include "iotdata_node_config.h"

#include "iotdata_node_config_device_e22900t22.h"
static bool _iapp_on_lora_changed(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *was, __attribute__((unused)) const iotdata_node_config_info_t *info) {
    ESP_LOGW("config", "lora %s changed (was %llu), restart required", row->name, (unsigned long long)was->u);
    return true;
}
#include "iotdata_node_config_device_batt.h"
static bool _iapp_on_batt_changed(const iotdata_node_config_row_t *row, __attribute__((unused)) const iotdata_node_config_value_t *was, __attribute__((unused)) const iotdata_node_config_info_t *info) {
    if (!iotdata_node_config_batt_apply())
        ESP_LOGW("config", "batt %s changed, but values not accepted", row->name);
    return false;
}
#include "iotdata_node_config_content.h"

#include "iotdata_node_console_config.h"
/* ONE `diag`, MEANING WHAT IT MEANS ON EVERY OTHER NODE: bare is the DIAGNOSTICS report, a
   subcommand is the recorder. Without this header a template app got the report ONLY -- so the
   recorder on a sensor could not be asked for `diag stat`, let alone `diag send`, while the relay
   had both. See iotdata_node_console_tlv.h. */
#include "iotdata_node_console_tlv.h"
#include "iotdata_node_console_runtime.h" /* the node layer's own counters on `node stat` -- I.28 */

// -----------------------------------------------------------------------------------------------------------------------------------------

// -----------------------------------------------------------------------------------------------------------------------------------------
// THIS BOARD'S POWER DIALECT -- the whole of what used to be iotdata_node_diagnostics_battery.h
//
// There are THREE diagnostics additions now and no fourth: power, frame, node. All three are
// mandatory, all three are named for their subject, and none of them knows what board it is on.
// What is left for an application is this: the chemistry map, the pins, and the two thresholds --
// the facts that are true of THIS hardware and of nothing else. Six lines of filling in a struct.
//
// It was a header of the platform's, and it had no business being one: it read battery_profile(),
// BATTERY_PCT_LOW, PIN_BATTERY_ADC and the divider capacitor directly, which is what kept the
// generic part of it unmandatory, unportable and untested. Those were never dependencies -- they
// are arguments, and an argument belongs to the caller.
// -----------------------------------------------------------------------------------------------------------------------------------------

static uint8_t power_chem_of(const battery_type_t type) {
    switch (type) {
    case BATTERY_TYPE_LIPO:
        return IOTDATA_NODE_BB_PW_CHEM_LIPO;
    case BATTERY_TYPE_LIFEPO4:
        return IOTDATA_NODE_BB_PW_CHEM_LIFEPO4;
    case BATTERY_TYPE_LIION:
    default:
        return IOTDATA_NODE_BB_PW_CHEM_LIION;
    }
}

/* THE BOARD, AS DATA. `adc` and `bod` are the CALLER'S buffers and may be NULL: a struct that
   pointed at this function's own locals would ship dead stack the moment it returned, which has
   happened twice in this tree already (see the encoder's TLV note). */
static iotdata_node_bb_power_board_t iapp_power_board(const bool battery_present, char *const adc, const size_t adcsz, char *const bod, const size_t bodsz) {
    const battery_profile_t *const prof = battery_profile();
    int min_mv = 0, max_mv = 0;
    battery_range_mv(prof, false, false, &min_mv, &max_mv);
    iotdata_node_bb_power_board_t b = {
        .present = battery_present,
        .chem = power_chem_of(prof->type),
        .cells = 1, /* 1S only: a series pack reads plausibly and gauges nonsense -- see the profile */
        .min_mv = min_mv,
        .max_mv = max_mv,
        .capacity_mah = prof->capacity_mah,
        .ratio_x100 = BATTERY_DIVIDER_RATIO_X100,
        .offset_mv = prof->offset_mv,
        .pct_low = BATTERY_PCT_LOW,
        .pct_critical = BATTERY_PCT_CRITICAL,
        .supply_nominal_mv = 3300,
        .measured = NULL,
        .supply_floor = NULL,
    };
    if (adc && battery_present)
        b.measured = snprintf_inline(adc, adcsz, "gpio%d/%dnf", (int)PIN_BATTERY_ADC, BATTERY_DIVIDER_C1_NF);
#if defined(D_PLATFORM_SUPPLY_FLOOR_LVL)
    /* The capability comes from d_platform_<platform>.h; a platform without one records no detail. */
    if (bod)
        b.supply_floor = snprintf_inline(bod, bodsz, "lvl%d", D_PLATFORM_SUPPLY_FLOOR_LVL);
#else
    (void)bod;
    (void)bodsz;
#endif
    return b;
}

static void power_startup(const int16_t now_mv) {
    iotdata_node_diagnostics_power_floor(now_mv);
}

static void power_describe(const bool battery_present) {
    char adc[32], bod[16];
    const iotdata_node_bb_power_board_t b = iapp_power_board(battery_present, adc, sizeof(adc), bod, sizeof(bod));
    iotdata_node_diagnostics_power_board(&b);
}

/* `ambient_c` is NULL when nothing measured one -- a pointer rather than a value so that absent
   stays distinguishable from a genuine 0 degC. It is rounded HERE, which is why the generic layer
   needs no math.h. */
static void power_sample(const battery_reading_t *const r, const float *const ambient_c, const uint32_t cycles, const int16_t was_mv, const uint8_t now_pct) {
    const iotdata_node_bb_power_board_t b = iapp_power_board(true, NULL, 0, NULL, 0);
    const int8_t degc = ambient_c ? (int8_t)lrintf(*ambient_c) : 0;
    iotdata_node_diagnostics_power_reading(&b, r->voltage_mv, now_pct, r->charging, ambient_c ? &degc : NULL, cycles, (was_mv > 0) ? battery_percent_of(was_mv, battery_profile(), false, false) : (uint8_t)IOTDATA_NODE_BB_PW_NO_PCT);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static void _iapp_node_status(const uint16_t station, iotdata_node_status_t *const out);
static bool _iapp_node_transmit(const uint8_t *const packet, const size_t len);
static int _iapp_node_config_build(uint8_t *buf, size_t size, iotdata_node_partial_t *partial, const uint8_t *sel, size_t sellen);
static int _iapp_node_config_build_written(uint8_t *buf, size_t size);
static bool _iapp_node_config_apply(const uint8_t *buf, size_t len, bool *reboot_out);
static bool _iapp_node_config_reset(void);

// -----------------------------------------------------------------------------------------------------------------------------------------

static const char *__tag_iapp = "iapp";

/* EVERY MODULE'S WORDS, THROUGH ONE EMITTER, INTO THE LOG. The node modules do not print: each one
 * hands finished lines to an emitter its owner registers, so the same module reads out at a relay's
 * console, in a gateway's MQTT reply and in a sensor's log without knowing which it is.
 *
 * THIS NODE HAS EXACTLY ONE PLACE TO PUT THEM, which is what makes it one function. A relay can
 * swap its emitter per command because something is waiting at its console for the answer; a
 * gateway swaps one in to collect a reply into a message. Nobody is waiting at a sensor -- its
 * console is polled at boot and in-window only -- so its log IS the answer, and a sensor that
 * registered no emitter would carry out a command and say nothing anywhere.
 *
 * THAT IS WHAT THIS FIXES (2026-12-12). The content module had NO emitter on this device class, so
 * every content word -- list, inspect, validate, manifests, and a fetch's own account of itself --
 * was computed and dropped. Observability that exists on two classes out of three is not
 * observability: it is a test that can only be written for the other two.
 *
 * ONE TAG, DELIBERATELY. It was "app" as a literal here before, with an XXX against it, because
 * this function used to stand above __tag_iapp and could not name it. Moving it below the tag is
 * the whole of that fix. */
static void _iapp_emit_log(const char *const line) {
    ESP_LOGI(__tag_iapp, "%s", line);
}

static filestore_esp32_t _iapp_filestore;
static iotdata_node_content_t _iapp_content;
static iotdata_node_content_manifests_t _iapp_offers; /* what it has been TOLD content is */
/* THE ONE TRANSFER THIS NODE IS FETCHING, if any -- one is the limit, and not arbitrarily: the
   store has a single insert slot, so a second would be refused below us anyway (§10's "at most one
   request outstanding").

   RTC-HELD SINCE 2026-12-13 (I.54(b)), so it survives a deep sleep. Before that, a transfer could
   only live inside one wake, which is why it had to INHIBIT sleep -- and on this class that meant a
   node held awake with its radio stopped, deaf, waiting out its own stall tolerance. The state is
   plain data with no pointers, so retaining it is sound; what does not survive is the meaning of
   its timestamps, because the tick clock restarts at zero on every wake, and
   `iotdata_node_content_transfer_resume()` is what restamps them.

   NOT _RTC_DATA_STRUCT'd IDLY: RTC memory is scarce and this is 80-odd bytes of it. It is spent
   because the alternative is that a sensor can never fetch an object bigger than one burst, which
   is every object worth fetching. */
static _RTC_DATA_STRUCT iotdata_node_content_transfer_t _iapp_transfer;
/* AND WHAT THE STORE CANNOT WORK OUT FOR ITSELF, which is the insert's IDENTITY. The bytes are on
   flash and their length is a fact about the file; the real id, the scratch id they are staging
   under, the declared size and the promised hash are not written down anywhere the store can read.
   Four values, kept here for `iotdata_node_content_insert_resume()` to be handed back.

   `magic` IS THE VALIDITY, by the same argument IAPP_STATE_MAGIC makes for the operating block:
   RTC_NOINIT memory is GARBAGE on a cold boot, not zeroes, so "is there a transfer to resume" cannot
   be answered by looking for a non-zero id. A resume driven by garbage would hand the store a
   scratch id that is somebody else's file. */
#define IAPP_INSERT_KEEP_MAGIC 0x494E5331u /* "INS1" */
typedef struct {
    uint32_t magic;
    uint32_t id, scratch, size;
    uint64_t crc;
} iapp_insert_keep_t;
static _RTC_DATA_STRUCT iapp_insert_keep_t _iapp_insert_keep;
/* THE RECEIVE WINDOW'S CADENCE, PERSISTED -- I.7(c). Plain RAM like the offers image and for the
   same reason: it is written to the datastore at the end of every cycle and read back at boot, so
   RTC would buy nothing and cost RTC space. What it saves is six hours of unreachability after a
   power cycle (see iotdata_node_window_persist_pack's note). */
static iotdata_node_window_state_t _iapp_window_image;
/* THE NODE, FOR THE CALLBACKS THAT HAVE NOWHERE ELSE TO GET IT. `iapp_state` is declared a couple
   of hundred lines below this point, and the content seam's handlers take no context -- so asking
   for the station and the sequence needs a pointer set once at init, exactly as the relay's
   equivalent does. */
static iotdata_node_t *_iapp_content_node = NULL;
/* THE TABLE'S PERSISTED IMAGE. Plain RAM and NOT _RTC_DATA_STRUCT, deliberately: it is written to
   the datastore at the end of every cycle and read back at boot, so RTC would buy nothing and cost
   RTC space -- which is scarce and is already spent on the things that must survive a sleep without
   a flash write. See THE WHOLE TABLE, ACROSS A RESTART in iotdata_node_content_manifest.h. */
static iotdata_node_content_manifests_state_t _iapp_offers_image;

/* HOW MANY FRAMES WE INVITE IN REPLY. Four, which is the relay's number and is taken from it
 * deliberately rather than tuned down for a small node: what the count buys is ROUND TRIPS, and a
 * round trip costs a sensor far more than it costs a relay -- the holder drains its queue on its
 * own tick with several seconds of jitter, and every one of those seconds is a second this node is
 * held awake with its radio powered. Fewer frames per ask would be more cautious about airtime and
 * much more expensive in battery.
 *
 * IT IS A CEILING AND NOT A DEMAND: the holder stops at whichever of the frames allowed, the bytes
 * it holds, and its radio runs out first. */
#ifndef IAPP_CONTENT_MAXFRAMES
#define IAPP_CONTENT_MAXFRAMES 4u
#endif

/* ASK FOR WHAT WE HAVE NOT GOT -- a RANGES TLV in a frame of our own, under our own sequence.
 *
 * §10 SAYS A REQUEST IS "NOT A FRAME OF ITS OWN", piggybacked on a cycle the station was sending
 * anyway, and the reason given is power: asking should cost no extra transmission and no extra
 * wake. THE RELAY DEVIATES BECAUSE IT IS MAINS-POWERED. A sensor is the node that rule was written
 * for -- and it still sends its own frame here, for a reason the rule does not cover:
 *
 *   BY THE TIME WE ASK, THE WAKE IS ALREADY SPENT. A transfer only progresses while this node is
 *   awake with its radio up, which is the expensive part; it is held there by the sleep inhibitor
 *   below, not by the asking. Against a wake already paid for, an eight-byte frame is noise. The
 *   saving §10 describes is the saving of a WAKE, and there is none left to save here.
 *
 *   AND PIGGYBACKING CANNOT PACE A TRANSFER. A reading goes out once a cycle; a 5 KB object needs
 *   tens of asks. Tying the asks to the readings would make the transfer take as many cycles as it
 *   needs frames -- hours for an object that otherwise takes minutes -- so the two cadences have to
 *   be independent. Piggybacking is still the right thing for the FIRST ask of a transfer somebody
 *   commanded while we were asleep, and that is a later refinement, not a different design.
 *
 * THE VALUE OUTLIVES THE ENCODE, which is not an accident: iotdata_encode_tlv() stores the pointer
 * and copies at iotdata_encode_end(), so `val` must still be alive at that call. It is a local of
 * this function and both calls are in it. This trap has been paid for twice in this tree. */
static bool _iapp_content_ask(const uint32_t now_ms) {
    if (_iapp_content_node == NULL || !iotdata_node_content_transfer_active(&_iapp_transfer))
        return false;
    /* ENOUGH WINDOW LEFT TO BE ANSWERED IN, and this is checked BEFORE transfer_ask() for a reason
     * that would otherwise make the guard worse than useless: that call COUNTS the attempt and
     * stamps the quiet clock, so asking into a window that is about to shut spends one of our
     * re-asks on an answer that cannot land, and then nothing is tried again for a whole re-ask
     * period. Refusing here costs nothing at all -- no airtime, no counter, no clock -- and the tick
     * below comes back a few milliseconds later, so the ask goes out at the start of the next window
     * instead of into the end of this one.
     *
     * MEASURED, 2026-12-12. A 128-byte object whose `content-fetch` landed 20ms before the window
     * closed: `asked 3, served 0, chunks 0, skipped 0, stale 0`, failing after the full 260s
     * tolerance -- while the gateway's journal records all three asks answered in full, `1 of 4
     * frame(s), 4 chunk(s), 135 byte(s)` each time. The kilobyte in the same run asked 4s after a
     * window opened, had its chunks 5.2s later, and completed. The difference between the two was
     * entirely where in the window the ask fell.
     *
     * THE MARGIN IS THE BUILD'S ROUND TRIP and not the derived figure. The derived one is a whole
     * cycle plus the drain (80s here) because it measures ask-to-answer ACROSS a sleep; what is
     * needed here is only the holder's drain and the airtime of a burst, which is what the build
     * constant has always been. Using the derived figure would exceed the window and refuse every
     * ask ever.
     *
     * AND AN ALWAYS-LISTENING NODE IS NEVER REFUSED: window_left_ms answers UINT32_MAX for one, so
     * this costs a relay exactly one comparison. A node held awake by an inhibitor IS refused while
     * its window is shut, which is correct and is not a regression -- the radio is stopped on that
     * path, so an ask sent there could not be answered either. */
    const uint32_t need_ms = (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S * 1000u;
    if (iotdata_node_window_left_ms(_iapp_content_node, now_ms) < need_ms)
        return false;
    uint8_t val[64];
    const size_t vlen = iotdata_node_content_transfer_ask(&_iapp_transfer, &_iapp_content, val, sizeof(val), (uint8_t)IAPP_CONTENT_MAXFRAMES, now_ms);
    if (vlen == 0u)
        return false; /* nothing outstanding: the last answer completed it, and the tick will land it */
    /* DELIBERATE LOSS OF OUR OWN ASK (iotdata_node_drop.h), which is a different failure from losing
       the answer: no answer is ever coming, so recovery rests entirely on the quiet clock noticing.
       Reported as asked-and-lost rather than not-asked, because stat_asked has already counted it. */
    if (iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, val, vlen)) {
        ESP_LOGW(__tag_iapp, "content: DROPPED our own request for %06" PRIx32 " ON PURPOSE (diag drop) -- it never reached the radio", _iapp_transfer.id);
        return false;
    }
    uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    iotdata_encoder_t enc;
    size_t len = 0;
    if (iotdata_encode_begin(&enc, frame, sizeof(frame), 0, iotdata_node_station(_iapp_content_node), iotdata_node_sequence(_iapp_content_node)) != IOTDATA_OK)
        return false;
    if (iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_CONTENT, val, (uint8_t)vlen) != IOTDATA_OK)
        return false;
    if (iotdata_encode_end(&enc, &len) != IOTDATA_OK)
        return false;
    const bool ok = _iapp_node_transmit(frame, len);
    if (ok)
        iotdata_node_sequence_used(_iapp_content_node);
    else
        ESP_LOGW(__tag_iapp, "content: could not put a request for %06" PRIx32 " on the air", _iapp_transfer.id);
    return ok;
}

/* THE STORE'S OWN VERDICT ON AN INSERT, SAID OUT LOUD -- and on this class it is the ONLY place it
 * could be said, which is why its absence went unnoticed for as long as it did. A relay and a
 * gateway have a console and an operator watching one; a sensor has a log and nothing else, and an
 * object that arrives over the air is resolved by the store's tick with no caller waiting on it.
 *
 * MEASURED 2026-12-13: a 5120-byte object assembled whole (`chunks 160`, `5120 of 5120 bytes`), was
 * destroyed at commit, and the node then answered `no such content id` about it. Nothing in between.
 * One line would have named the reason the first time it happened. */
static void _iapp_content_event(const iotdata_node_content_event_t ev) {
    if (ev == IOTDATA_NODE_CONTENT_EVENT_NONE)
        return;
    uint32_t id = 0u, have = 0u, want = 0u;
    iotdata_node_content_insert_progress(&_iapp_content, &id, &have, &want);
    if (ev == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED)
        ESP_LOGW(__tag_iapp, "content: %06" PRIx32 " %s -- %s, at %" PRIu32 " of %" PRIu32 " byte(s), and the scratch is gone", id, iotdata_node_content_event_name(ev),
                 iotdata_node_content_status_name(iotdata_node_content_insert_why(&_iapp_content)), have, want);
    else
        ESP_LOGI(__tag_iapp, "content: %06" PRIx32 " %s (%" PRIu32 " byte(s))", id, iotdata_node_content_event_name(ev), want);
}

static void _iapp_node_content(const uint8_t *const val, const uint8_t vlen, const uint32_t now_ms) {
    /* DELIBERATE LOSS, FIRST OF ALL AND ABOVE EVERY COUNTER (iotdata_node_drop.h), in the same place
       and for the same reason as the relay's and the gateway's hooks: a rule armed by `diag drop
       rx ...` means this value must be treated as if it had never arrived, so nothing below sees it
       -- not the transfer, not the offers table, and not their statistics. */
    if (iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, val, (size_t)vlen)) {
        ESP_LOGW(__tag_iapp, "content: DROPPED an inbound value ON PURPOSE (diag drop) -- %u byte(s)", (unsigned)vlen);
        return;
    }
    uint8_t kind = 0;
    if (!iotdata_content_header_decode(val, vlen, &kind, NULL, NULL))
        return;
    /* CHUNKS: THE ANSWER TO SOMETHING WE ASKED FOR. It arrives as a down frame addressed to us.
       Every refusal inside is survivable -- we simply ask again -- so nothing here is logged at
       warning level for a frame that merely did not fit our state. */
    if (kind == IOTDATA_CONTENT_CHUNKS) {
        if (!iotdata_node_content_transfer_active(&_iapp_transfer))
            return; /* somebody else's transfer, overheard -- and opportunistic use of it is a later rung */
        const iotdata_node_content_status_t rc = iotdata_node_content_transfer_on_chunks(&_iapp_transfer, &_iapp_content, val, vlen, now_ms);
        uint32_t have = 0u, want = 0u;
        iotdata_node_content_insert_progress(&_iapp_content, NULL, &have, &want);
        if (rc == IOTDATA_NODE_CONTENT_OK)
            ESP_LOGI(__tag_iapp, "content: %06" PRIx32 " %" PRIu32 " of %" PRIu32 " bytes", _iapp_transfer.id, have, want);
        else
            ESP_LOGD(__tag_iapp, "content: chunks not taken -- %s (skipped %" PRIu32 ", stale %" PRIu32 ")", iotdata_node_content_status_name(rc), _iapp_transfer.stat_skipped, _iapp_transfer.stat_stale);
        return;
    }
    if (kind == IOTDATA_CONTENT_MANIFEST) {
        uint32_t id = 0u;
        const iotdata_node_content_status_t rc = iotdata_node_content_manifest_on_wire(&_iapp_offers, &_iapp_content, val, vlen, now_ms, &id);
        char line[IOTDATA_NODE_CONTENT_MANIFEST_STR_MAX + 1];
        if (rc == IOTDATA_NODE_CONTENT_OK)
            ESP_LOGI(__tag_iapp, "content: offer heard -- %s", iotdata_node_content_manifest_str(line, sizeof(line), iotdata_node_content_manifest_find(&_iapp_offers, id), now_ms));
        else
            ESP_LOGW(__tag_iapp, "content: offer %06" PRIx32 " not taken -- %s", id, iotdata_node_content_status_name(rc));
    }
}

/* START FETCHING AN OBJECT WE HAVE BEEN OFFERED. The size and the hash come from the MANIFEST and
 * nowhere else -- a transfer verifies what arrives against what it was promised, which is the whole
 * of what an offer is for -- so this refuses an id nobody has described rather than inventing a
 * size to ask for.
 *
 * REACHED FROM THE AIR, which is the point of it on this device class: this is registered as the
 * requester behind `content-fetch`, because a sensor's console is polled at boot and in-window only
 * and reaching it externally RESETS the node -- discarding the very offer the fetch would name. */
static iotdata_node_content_status_t _iapp_content_fetch(const uint32_t id, const uint32_t now_ms) {
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&_iapp_offers, id);
    if (m == NULL || m->size == 0u)
        return IOTDATA_NODE_CONTENT_ERR_ABSENT; /* nobody has told us what this is */
    uint32_t total = 0u, held = 0u;
    if (iotdata_node_content_stat(&_iapp_content, id, &total, &held) && held == total)
        return IOTDATA_NODE_CONTENT_ERR_HELD; /* already have it whole -- not "busy", see the status */
    /* THE PACING IS SET BEFORE THE TRANSFER BEGINS, AND THE ORDER IS LOAD-BEARING. begin() hands
     * `stall_s` to insert_begin -- it is the STORE's patience with the assembly -- so a policy set
     * afterwards reaches the re-ask timing and never reaches the store. This file got that wrong
     * once and the result was I.37 in a new costume: a 90s re-ask against a 30s insert timeout, so
     * the store abandoned a perfectly healthy assembly (12 of 32 chunks, `skipped 0`) a full minute
     * before the transfer was due to ask again. policy_set() DOES guard the inequality -- it widens
     * stall_s to 2*reask + roundtrip and counts stat_widened -- and that guard is simply not
     * consulted by an insert that has already started. The struct's own note says it: "begin() needs
     * stall_s before there is a transfer to hang it on".
     *
     * THE NUMBERS ARE THIS NODE'S OWN, DERIVED AND NOT GUESSED. The build constants (REASK_S 25,
     * ROUNDTRIP_S 20) are sized for an always-on node, from the one term that matters there: the
     * holder drains its down queue on its own tick with 6-9s of jitter. On a node that listens only
     * part of the time there is a second term, and it dominates:
     *
     *   AN ANSWER THAT MISSES OUR WINDOW CANNOT ARRIVE UNTIL THE NEXT ONE. So one exchange is worth
     *   the holder's drain PLUS a whole cycle, and a re-ask timed on the drain alone fires two or
     *   three times per answer -- each one a frame nothing was waiting for, and a `skipped` run at
     *   this end when the duplicate lands. Measured: a 256-byte object went `asked 5, served 2,
     *   chunks 8, skipped 2` on one run and `asked 1, served 1, chunks 4, skipped 0` on another --
     *   same code, same bench, the only difference being where the window fell.
     *
     * AND IT COMES FROM A SETTING RATHER THAN A CONSTANT because the cycle is one: a node
     * reconfigured to a ten-minute window would still be carrying a sixty-second assumption. The
     * build value is still in the sum, so a very short cycle cannot ask faster than a holder can
     * answer. stall_s is not computed here at all: policy_set's own clamp derives the only value
     * that can be right from the two numbers below, and it is the one of the three an operator
     * cannot get wrong by stating it too small. */
    /* THE ROWS ARE READ, because the three of them exist on this node (iotdata_node_config_content.h
     * is in its table) and this file simply never read them -- so until now a row typed at a sensor
     * did nothing at all, while the relay read all three. That is the kind of difference between
     * classes a test suite cannot see and an operator discovers in a field.
     *
     * A WINDOW IS A FLOOR, NOT A PREFERENCE, and the first version of this got that wrong in a way
     * worth recording. It read the rows and derived only where a row was 0 -- the module's own
     * precedence, where 0 means "I am not stating this one". THAT QUESTION CANNOT BE ASKED OF THE
     * CONFIG FRAMEWORK. The store is DENSE and the config default for each of these rows IS the
     * build default -- there is a _Static_assert in iotdata_node_content_transfer.h pinning them
     * together as "one number in two places" -- so all three read back non-zero on a node nobody
     * has ever configured, and the derivation never ran. iotdata_node_config.h says so in full
     * where it explains why `conf written` is not differs-from-default, and names the fix: a
     * per-row CHOSEN flag in the image, sequenced with the SETTINGS lift (I.25). Until that exists
     * a read of these rows cannot tell an operator's 25 from the build's 25.
     *
     * MEASURED, on 2026-12-12: `pacing -- re-ask 25s, round trip 20s, store patience 90s (cycle
     * 60s, configured)` -- and a kilobyte to this node went `asked 3, served 2, chunks 12, skipped
     * 5` and then `no such content id`. A 25s re-ask on a 60s cycle re-asks twice before any answer
     * can physically land, and a 90s patience ends the insert inside two cycles. The same object
     * transferred whole the day before on the derived figures. It is I.37 in its third costume: four
     * healthy-looking counters and no object.
     *
     * SO THE DERIVATION IS A FLOOR OVER WHATEVER THE ROWS SAY, in the same direction and for the
     * same reason policy_set raises stall_s and never shortens the re-ask: RAISING a re-ask period
     * spends LESS airtime on a shared medium, so it is the safe way to be wrong, and a period below
     * one cycle guarantees asking again before an answer can arrive. An operator who states 300s
     * keeps 300s. One who states 25s on a 60s cycle gets 90s, because 25s is not a figure this
     * hardware can honour -- the same judgement as a store that refuses to be more patient than its
     * own writer. stall_s is never touched here: policy_set's clamp computes the only value that can
     * be right from the two numbers above, and it is the one number an operator cannot get wrong by
     * stating it too small. */
    const iotdata_node_content_transfer_policy_t stated = {
        .reask_s = iotdata_node_config_u16(CONTENT_TRANSFER_REASK_S),
        .roundtrip_s = iotdata_node_config_u16(CONTENT_TRANSFER_ROUNDTRIP_S),
        .stall_s = iotdata_node_config_u16(CONTENT_TRANSFER_STALL_S),
    };
    iotdata_node_content_transfer_policy_t pol = stated;
    const uint32_t cycle_s = iotdata_node_window_every_s(_iapp_content_node);
    bool raised = false;
    if (cycle_s > 0u) {
        /* AN ANSWER THAT MISSES OUR WINDOW CANNOT ARRIVE UNTIL THE NEXT ONE, so one exchange is
           worth the holder's drain PLUS a whole cycle. The re-ask sits one margin above the round
           trip, as 25 sits above 20 in the build. */
        const uint32_t round_s = cycle_s + (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S;
        /* AND ROUNDED UP TO A WHOLE CYCLE, which makes the stated period the one we can actually
           keep. An ask only leaves when there is window left to be answered in (see
           _iapp_content_ask), so in practice every ask goes out near the START of a window -- which
           means the real interval between asks is always a multiple of the cycle whatever this says.
           A 90s figure on a 60s cycle therefore describes an exchange that never happens: the due
           instant falls just after a window shuts, the ask waits for the next opening, and the
           EFFECTIVE period is 120s. Saying 90 and doing 120 is not merely untidy -- policy_set
           derives the store's patience from this number (2*reask + roundtrip), so an understated
           period understates the tolerance and the insert can be abandoned between two asks that
           were always going to be that far apart. Rounding up makes the arithmetic honest: 120s
           stated, 320s of patience, three asks inside it. */
        const uint32_t reask_s = (((round_s + 10u) + cycle_s - 1u) / cycle_s) * cycle_s;
        if ((uint32_t)pol.roundtrip_s < round_s) {
            pol.roundtrip_s = (uint16_t)((round_s > 0xFFFFu) ? 0xFFFFu : round_s);
            raised = true;
        }
        if ((uint32_t)pol.reask_s < reask_s) {
            pol.reask_s = (uint16_t)((reask_s > 0xFFFFu) ? 0xFFFFu : reask_s);
            raised = true;
        }
    }
    iotdata_node_content_transfer_policy_set(&_iapp_transfer, &pol);
    /* WHAT IT WILL ACTUALLY DO, asked of the module after the clamp rather than printed from what
     * went in -- the figures above are a request and `stall_s` in particular is usually not one of
     * them. `cycle` is reported too, because it is the input that is not visible anywhere else.
     * AND WHETHER THE WINDOW RAISED ANYTHING, which is the one thing a reader cannot work out from
     * the numbers: it was the difference between a transfer that completed and one that did not,
     * and the old suffix said "configured" in both cases because every row reads as stated. */
    ESP_LOGI(__tag_iapp, "content: pacing -- re-ask %" PRIu32 "s, round trip %" PRIu32 "s, store patience %" PRIu32 "s (cycle %" PRIu32 "s%s)", iotdata_node_content_transfer_reask_s(&_iapp_transfer),
             iotdata_node_content_transfer_roundtrip_s(&_iapp_transfer), iotdata_node_content_transfer_stall_s(&_iapp_transfer), cycle_s,
             raised ? ", raised to what a window allows" : ", as configured");
    const iotdata_node_content_status_t rc = iotdata_node_content_transfer_begin(&_iapp_transfer, &_iapp_content, id, m->size, m->hash, now_ms);
    if (rc != IOTDATA_NODE_CONTENT_OK)
        return rc;
    /* WRITE DOWN WHAT A RESUME WILL NEED -- I.54(b). The scratch id is probed by the store, so it is
       only knowable AFTER begin, and it is the one of the four that cannot be recovered from the
       manifest afterwards: the file on flash is named for it. Kept here, at the one site that starts
       an insert, rather than snapshotted by whatever notices a wake -- a snapshot taken elsewhere can
       be forgotten, and the symptom of forgetting is a resume aimed at the wrong file. */
    _iapp_insert_keep = (iapp_insert_keep_t){
        .magic = IAPP_INSERT_KEEP_MAGIC,
        .id = id,
        .scratch = iotdata_node_content_insert_scratch(&_iapp_content),
        .size = m->size,
        .crc = m->hash,
    };
    ESP_LOGI(__tag_iapp, "content: fetching %06" PRIx32 ", %" PRIu32 " byte(s), %" PRIu32 " chunk(s)", id, m->size, iotdata_content_chunks_for(m->size));
    (void)_iapp_content_ask(now_ms);
    return IOTDATA_NODE_CONTENT_OK;
}

/* THE TRANSFER'S OWN TICK: notice the store has finished with the insert, and re-ask when an answer
   has not come. The DECISION of when to re-ask is the module's (`_transfer_due`), not this file's --
   see the long note on the relay's equivalent for why that moved down. */
static void _iapp_content_transfer_tick(const uint32_t now_ms) {
    if (!iotdata_node_content_transfer_active(&_iapp_transfer))
        return;
    if (!iotdata_node_content_transfer_tick(&_iapp_transfer, &_iapp_content)) {
        /* SNARFED IS IN THE SUMMARY, because a transfer's account is not complete without it: with
           I.51 in play, bytes can arrive that cost us no ask at all, and a reader comparing `asked`
           against `chunks` would otherwise find arithmetic that does not close. It also rules the
           snarf door in or out when a transfer goes wrong, which took a journal and two logs to do
           the first time. */
        ESP_LOGI(__tag_iapp, "content: transfer of %06" PRIx32 " ended (asked %" PRIu32 ", served %" PRIu32 ", snarfed %" PRIu32 ", chunks %" PRIu32 ", skipped %" PRIu32 ", stale %" PRIu32 ")", _iapp_transfer.id,
                 _iapp_transfer.stat_asked, _iapp_transfer.stat_served, _iapp_transfer.stat_snarfed, _iapp_transfer.stat_chunks, _iapp_transfer.stat_skipped, _iapp_transfer.stat_stale);
        return;
    }
    /* THE HOLDER HAS TOLD US, REPEATEDLY, THAT IT HAS NONE OF IT -- I.56. Three refusals a round
     * trip apart, with no bytes in between, so there is nothing left to wait for: end the insert
     * with the status we were actually given rather than letting `stall_s` spend another five
     * minutes arriving at `timed out`. The store's tick reports the event on the next pass, so the
     * log line names the object and the reason without this site saying it twice. */
    if (iotdata_node_content_transfer_refused(&_iapp_transfer)) {
        ESP_LOGW(__tag_iapp, "content: %06" PRIx32 " refused %" PRIu32 " time(s) -- the holder has none of it, so giving up rather than waiting out the stall", _iapp_transfer.id, _iapp_transfer.stat_naks);
        iotdata_node_content_insert_abort(&_iapp_content, IOTDATA_NODE_CONTENT_ERR_ABSENT);
        return;
    }
    /* NEVER HAVING MANAGED TO ASK IS ITSELF A REASON TO ASK, independent of the pacing. The first
     * ask is sent by _iapp_content_fetch and not by this clock, so if the window guard above refused
     * it -- the command having arrived near the end of a window -- `due` would not come true until a
     * whole re-ask period after begin(), and the transfer would sit silent for most of its own
     * tolerance having spent nothing. stat_asked is 0 only until one attempt is actually made, so
     * this fires at the first window with room in it and then never again. */
    if (_iapp_transfer.stat_asked == 0u || iotdata_node_content_transfer_due(&_iapp_transfer, now_ms))
        (void)_iapp_content_ask(now_ms);
}

/* A TRANSFER IN FLIGHT FORBIDS SLEEP, which is the reason the inhibitor registry exists at all --
 * iotdata_node_sleep.h's own note names "a content transfer in flight" as a case it was built for.
 *
 * AND IT IS HONOURED IN THE RECEIVE LOOP, NOT AT THE SLEEP DECISION, which is the part that matters
 * on this device class. The deep-sleep path's wait loop ticks the store but the radio has already
 * been stopped by then, so a node held THERE is awake, powered and DEAF -- it would wait out the
 * whole stall tolerance without a single chunk arriving, every cycle. The receive-window loop is
 * the one place that holds the node with its radio up and reads frames, so that is where a transfer
 * is allowed to keep it. The same lesson the console lock learned in 2026-12-10, in a new costume. */
/* A TRANSFER IN FLIGHT FORBIDS SLEEP, which is the reason the inhibitor registry exists at all --
 * iotdata_node_sleep.h's own note names "a content transfer in flight" as a case it was built for.
 *
 * AND IT IS HONOURED IN THE RECEIVE LOOP, NOT AT THE SLEEP DECISION, which is the part that matters
 * on this device class. The deep-sleep path's wait loop ticks the store but the radio has already
 * been stopped by then, so a node held THERE is awake, powered and DEAF -- it would wait out the
 * whole stall tolerance without a single chunk arriving, every cycle. The receive-window loop is
 * the one place that holds the node with its radio up and reads frames, so that is where a transfer
 * is allowed to keep it. The same lesson the console lock learned in 2026-12-10, in a new costume.
 *
 * I RETIRED THIS ON 2026-12-13 AND PUT IT BACK THE SAME DAY, which is worth the lines it costs.
 * I.54(b) option (B) lets a transfer survive a deep sleep, and I read that as "so nothing needs to
 * stay awake for it". Wrong, and the bench said so within the hour: every sensor transfer in
 * node.content_transfer_one_frame came back `asked 3, served 0, chunks 0` and timed out, while both
 * relay items passed.
 *
 * THE MEASUREMENT, because it is the whole argument. A sensor asks inside its 30s window; the
 * gateway answers that ask about seven seconds later and the down-frame goes out on its next drain
 * tick -- so the four-frame answer landed, three times running, 13 to 15 seconds AFTER the window
 * had closed:
 *
 *     sensor1 window closed  uptime 1842096        gateway served 11:42:12  4 of 4 frames, 796 bytes
 *     sensor1 window opened  uptime 1872356        (nothing arrived in between)
 *
 * TWO TIMESCALES, AND I CONFLATED THEM. (B) removes the need to stay awake ACROSS CYCLES, because a
 * transfer that sleeps can now be picked up again. It says nothing about the seconds between asking
 * and being answered WITHIN one exchange, and that is what this predicate was holding open.
 *
 * SO IT IS BACK EXACTLY AS IT WAS, deliberately unrefined. The bounded version -- hold the radio up
 * only while an answer is still plausible (`quiet_ms < roundtrip_s`), and let the node sleep between
 * attempts instead of waiting out `stall_s` awake -- is the right shape and is strictly better than
 * this on a dead holder. It is NOT built here, because the measured round trip above (13-15s after a
 * close, so up to ~45s from the ask) is larger than the 20s `roundtrip_s` default it would be bounded
 * by, and shipping it on those figures would reproduce this same failure in a narrower window. It
 * wants the measurement first, which is I.54's remaining work rather than a line to guess at. */
static bool _iapp_content_inhibits_sleep(__attribute__((unused)) const uint32_t now_ms, const char **const why) {
    if (!iotdata_node_content_transfer_active(&_iapp_transfer))
        return false;
    if (why != NULL)
        *why = "a content transfer is in flight";
    return true;
}

/* NO TABLE SEAM AT ALL ANY MORE. The only table this node ever had rows for was CONTENT's, and
   that became the STATUS volume group plus the CONTENT TLV's own inventory (§15) -- the two
   callbacks below. A simple sensor keeps no tables of stations, so a count/row pair here would
   answer 0 and false to everything that asked. */

/* WHAT WE HAVE, when asked: the inventory, in either scope and for any selection. */
/* A CONTENT TLV FROM A FRAME THAT WAS NOT FOR US. The narrow door: everything it can do is take
 * CHUNKS of the object this node is already fetching, and the module refuses the rest -- no
 * transfer running, a different id, or a run that does not land on our high-water mark.
 *
 * WHY A SENSOR IS WHERE THIS PAYS. Two sensors on one cycle fetching one object ask at different
 * moments and listen at different moments, so each is awake for answers the other paid for. The
 * holder serves a burst per ask; whichever of us is listening takes it. Neither spends an extra
 * frame, and on a shared medium a frame is the scarce thing.
 *
 * IT IS NOT A MESH AND NOT A CACHE. We do not relay, we do not answer, and we do not remember an
 * offer we were not sent -- see `content_overheard` in the runtime for why those are all one rule.
 * The 5 K rung is where the VALUE of this is measured; this is only the mechanism. */
static void _iapp_node_content_overheard(const uint8_t *const val, const uint8_t vlen, const uint32_t now_ms) {
    if (_iapp_content_node == NULL)
        return;
    /* THE RX DROP HOOK APPLIES HERE TOO, above the snarf and not inside it: a deliberate-loss test
     * that drops inbound content must be able to drop what we overhear, or a transfer under a drop
     * rule could quietly complete on snarfed bytes and the rule would read as broken (I.46). */
    if (iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, val, (size_t)vlen))
        return;
    const uint32_t before = _iapp_transfer.stat_chunks;
    if (iotdata_node_content_transfer_snarf(&_iapp_transfer, &_iapp_content, val, (size_t)vlen, now_ms) != IOTDATA_NODE_CONTENT_OK)
        return;
    uint32_t have = 0u, want = 0u;
    iotdata_node_content_insert_progress(&_iapp_content, NULL, &have, &want);
    ESP_LOGI(__tag_iapp, "content: %06" PRIx32 " snarfed %" PRIu32 " chunk(s) from somebody else's answer -- %" PRIu32 " of %" PRIu32 " bytes, free of charge", _iapp_transfer.id,
             _iapp_transfer.stat_chunks - before, have, want);
}

static int _iapp_node_content_inventory(uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const p) {
    return iotdata_node_content_inventory_build(&_iapp_content, &_iapp_offers, buf, size, sel, sellen, p, (uint32_t)hw_time_ms());
}

/* HOW MUCH of it, for every STATUS report. */
static void _iapp_node_content_status(iotdata_node_status_content_t *const out) {
    iotdata_node_content_summary(&_iapp_content, &_iapp_offers, out, (uint32_t)hw_time_ms());
}

static iotdata_node_control_result_t _iapp_node_control(__attribute__((unused)) const uint16_t station, const uint8_t subject, const uint8_t action, const uint8_t *const val, const uint8_t vlen, const uint32_t now_ms,
                                                        const char **const reason) {
    switch (subject) {
    case IOTDATA_NODE_SUBJECT_RECORDER:
        return iotdata_node_control_result_of(iotdata_node_diagnostics_control(subject, action, val, vlen));
    case IOTDATA_NODE_SUBJECT_STORE:
        return iotdata_node_content_control(subject, action, val, vlen, now_ms, reason);
    default:
        return IOTDATA_NODE_CONTROL_RESULT_UNKNOWN; /* not ours: the node layer counts it unknown */
    }
}

static const uint8_t _iapp_control_actions[] = { IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTION_PAIRS IOTDATA_NODE_CONTENT_CONTROL_ACTION_PAIRS };
#define IAPP_CONTROL_ACTIONS_COUNT ((uint8_t)(sizeof(_iapp_control_actions) / 2u))

/* -------------------------------------------------------------------------------------------------
 * THE APPLICATION'S CONTROL KEYS, AND WHY THEY ARRIVE BY TWO DIFFERENT ROUTES.
 *
 * The HANDLER comes through the descriptor, like every other app hook: the trampoline below reads
 * `app_spec` at CALL time, by which point the app's own definition exists.
 *
 * The INVENTORY cannot. `iapp_running_t::node_config` is a `const` member written by a static
 * initialiser, and `control_app_keys` is a POINTER inside it -- so its value has to be known where
 * that initialiser is written, which is here, long before the app's descriptor is defined at the
 * bottom of the file. The same constraint APP_CONFIG_ENTRIES already solves the same way: the app
 * defines a macro BEFORE including this template, and the template expands it.
 *
 * SO AN APP WITH COMMANDS SAYS SO TWICE -- the keys as a macro, the handler in the descriptor --
 * and `make check` in the control tool is what keeps a vocabulary from drifting from a dispatch
 * branch. An app with neither says nothing and gets NULL/0, which iotdata_node_control_encode
 * reads as "this application implements none", and that is a complete and correct answer: it is
 * what every node built on this template reported before 2026-12-07.
 * ------------------------------------------------------------------------------------------------- */

#ifdef APP_CONTROL_APP_KEYS
static const uint8_t _iapp_control_app_keys[] = { APP_CONTROL_APP_KEYS };
#define IAPP_CONTROL_APP_KEYS_PTR   _iapp_control_app_keys
#define IAPP_CONTROL_APP_KEYS_COUNT ((uint8_t)(sizeof(_iapp_control_app_keys) / sizeof(_iapp_control_app_keys[0])))
#else
#define IAPP_CONTROL_APP_KEYS_PTR   NULL
#define IAPP_CONTROL_APP_KEYS_COUNT 0u
#endif

/* DECLARED HERE, DEFINED BELOW. The const cfg initialiser a few lines down needs this symbol, and
   the body needs `app_spec`, `app_state` and `_iapp_operating`, none of which exist yet. */
static iotdata_node_control_result_t _iapp_control_app(const uint16_t station, const uint8_t key, const uint8_t *const val, const uint8_t vlen, const uint32_t now_ms, const char **const reason);

// -----------------------------------------------------------------------------------------------------------------------------------------
// APP STATE
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IAPP_STATE_MAGIC 0xB1E28003UL
#define IAPP_STATE_TAG   0xB1E28004UL

typedef struct {
    _RTC_DATA_STAMP_ENTRY;
    iotdata_node_version_caps_t caps;
    iotdata_node_t node;
    uint32_t restarts;
    uint32_t tx_cycles;   /* wake cycles since the last restart              */
    uint32_t tx_count;    /* packets transmitted                             */
    uint32_t tx_errors;   /* packets the radio would not take                */
    int16_t battery_mv;   /* last reading, for the charging trend bit        */
    bool battery_present; /* a divider answered the probe at restart         */
    bool lora_present;    /* E22 NVM configuration verified this power cycle */
    /* WHEN ANYTHING IS REPORTED is not kept here any more: the schedule lives in the settings
       block and is driven by iotdata_node_schedule_* over the node, which is in this same RTC
       struct and so survives deep sleep with its stamps intact. This held a startup bitmap and a
       retry count -- the third copy of a mechanism the gateway and the relay each had one of. */
    bool schedule_begun;
    uint64_t cycle_due_rtc_us; /* RTC time the NEXT deep-sleep cycle is due; 0 = unanchored */
    app_operating_t app;
} iapp_operating_t;

typedef struct {
    datastore_t datastore;
    iotdata_node_state_t node;
    iotdata_node_settings_t node_settings; /* the PROTOCOL's own: station id, reporting, receive */
    const iotdata_node_params_t node_config;
    uint8_t packet_buffer[IOTDATA_MAX_PACKET_SIZE];
    uint32_t cycle_due_ms; /* absolute tick the NEXT cycle is due; 0 until anchored  */
    bool console_up;       /* the console was brought up this wake -- see IOTDATA_CONSOLE_EXTERNAL_RESETS_ONLY */
    app_running_t app;
} iapp_running_t;

static _RTC_DATA_STRUCT iapp_operating_t _iapp_operating;
static iapp_running_t _iapp_running = { 
    .node_config = {
        .caps = &_iapp_operating.caps,
        .status = _iapp_node_status,
        .tx = _iapp_node_transmit,
        .control = _iapp_node_control,
        .content = _iapp_node_content,
        .content_overheard = _iapp_node_content_overheard,
        .content_inventory = _iapp_node_content_inventory,
        .status_content = _iapp_node_content_status,
        .control_actions = _iapp_control_actions,
        .control_actions_count = IAPP_CONTROL_ACTIONS_COUNT,
        .control_app = _iapp_control_app,
        .control_app_keys = IAPP_CONTROL_APP_KEYS_PTR,
        .control_app_keys_count = IAPP_CONTROL_APP_KEYS_COUNT,
        .diag = IOTDATA_NODE_DIAGNOSTICS_PULL,
        .receive_every_s = IOTDATA_NODE_RECEIVE_EVERY_S,
        .receive_window_s = IOTDATA_NODE_RECEIVE_WINDOW_S,
        .settings = &_iapp_running.node_settings,
        .state = &_iapp_running.node,
        .config_build = _iapp_node_config_build,
        .config_build_written = _iapp_node_config_build_written,
        .config_apply = _iapp_node_config_apply,
        /* NODE/RESET's config half (I.19). Wired beside `config_apply` because it needs the same
           thing that one does and nothing else: the datastore, which only an app has. */
        .config_reset = _iapp_node_config_reset,
        .packet_max = LORA_PACKET_SIZE_MAX,
        /* WHAT THIS NODE ORIGINATES: the one variant it encodes its telemetry with. PACKET_VARIANT
           is the including app's -- the same constant its packet_build() hands to
           iotdata_encode_begin() -- so the report and the packets cannot disagree. Deliberately NO
           default here: an app that includes this template and names no variant fails to compile,
           which is the project's rule for the variant maps themselves (iotdata.c refuses without
           one of the three) and better than guessing which telemetry a board sends. */
        .variants_produced = IOTDATA_NODE_VARIANT_BIT(PACKET_VARIANT),
    }, 
};

typedef struct {
    iapp_operating_t *const operating;
    iapp_running_t *const running;
} iapp_state_t;
typedef struct {
    app_operating_t *const operating;
    app_running_t *const running;
} app_state_t;

static iapp_state_t iapp_state = { .operating = &_iapp_operating, .running = &_iapp_running };
static app_state_t app_state = { .operating = &_iapp_operating.app, .running = &_iapp_running.app };

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

typedef enum {
    IAPP_EV_OK,
    IAPP_EV_SLEEP_DEEP,
    IAPP_EV_SLEEP_LIGHT,
    IAPP_EV_FAIL
} iapp_event_t;

typedef void (*app_func_init_log_t)(app_state_t *const as, iotdata_node_t *const node, char *const buf, const size_t len);
typedef iapp_event_t (*app_func_init_entry_t)(app_state_t *const as, iotdata_node_t *const node, const esp_reset_reason_t reset_reason);
typedef iapp_event_t (*app_func_init_rtc_t)(app_state_t *const as, iotdata_node_t *const node, iotdata_node_version_caps_t *const caps);
typedef iapp_event_t (*app_func_init_datastore_t)(app_state_t *const as, iotdata_node_t *const node, datastore_t *const ds);
typedef iapp_event_t (*app_func_init_final_t)(app_state_t *const as, iotdata_node_t *const node, const esp_reset_reason_t reset_reason);
typedef iapp_event_t (*app_func_sleep_t)(app_state_t *const as, iotdata_node_t *const node, uint32_t *const sleep_ms, const uint32_t start_ms, const uint32_t awake_ms, bool deepsleep);
typedef iapp_event_t (*app_func_exec_packet_t)(app_state_t *const as, iotdata_node_t *const node, const uint32_t cycle, const bool battery_present, const battery_reading_t *const battery, const int16_t battery_mv_was, uint8_t *const buf,
                                               const size_t len, const bool advertise, size_t *const transmit);
typedef iapp_event_t (*app_func_exec_final_t)(app_state_t *const as, iotdata_node_t *const node, const uint32_t start_ms);
typedef void (*app_func_fail_t)(app_state_t *const as, iotdata_node_t *const node);

/* THE APPLICATION'S OWN CONTROL COMMANDS -- the CONTROL TLV, which is the application's entire to
   allocate in since the platform's verbs moved to REQUEST (2026-12-06). 256 keys, no range rule and
   no action byte: the KEY is the command and the value is whatever that command takes.
 *
 * `station` IS NOT PASSED ON, unlike the platform's own control hook: an application command is
 * addressed to this node and a handler that varied by station would be answering for somebody
 * else. The node's own station is available from `node` if a handler ever wants it. */
typedef iotdata_node_control_result_t (*app_func_control_app_t)(app_state_t *const as, iotdata_node_t *const node, const uint8_t key, const uint8_t *const val, const uint8_t vlen, const uint32_t now_ms, const char **const reason);

/* AN EXTRA PACKET ROUND, AFTER THE RECEIVE WINDOW AND BEFORE THE RADIO GOES DOWN. Optional: NULL
   means this app has nothing that a downlink can ask it to send right now.
 *
 * WHY IT HAS TO BE A SECOND ROUND AT ALL, which is the whole reason this hook exists: the cycle
 * builds and transmits its packet BEFORE it opens the window (see the loop below), because the
 * window is what costs power and a reading should not wait on it. So a command asking for a reading
 * NOW arrives strictly after this cycle's reading has already gone. Honouring it means building
 * another packet -- and doing so while the radio is still started, which is why this is called
 * here rather than left to the next cycle.
 *
 * THE PENDING STATE IS THE APP'S, not the template's. The template does not know what a trigger
 * means or what it carries -- only that one may have arrived -- so the hook is asked every window
 * and returns false when there is nothing to do. That is the same shape as `reboot`, which
 * iotdata_node_on_frame sets inside the window for the cycle to act on after it closes. */
typedef bool (*app_func_exec_trigger_t)(app_state_t *const as, iotdata_node_t *const node, uint8_t *const buf, const size_t len, size_t *const out);

typedef struct {
    const char *name;
    uint8_t variant;
    app_func_init_log_t func_init_log;
    app_func_init_entry_t func_init_entry;
    app_func_init_rtc_t func_init_rtc;
    app_func_init_datastore_t func_init_datastore;
    /* THE APP'S OWN CONSOLE COMMANDS, beside the platform's built-ins. NULL and 0 are a complete
       answer: a node with nothing of its own to offer still gets `help`, `vers`, `stat`, `conf`
       and `sett`, which is the whole point of the console being mandatory rather than optional. */
    const iotdata_node_console_t *console;
    size_t console_count;
    app_func_init_final_t func_init_final;
    app_func_sleep_t func_sleep;
    app_func_exec_packet_t func_exec_packet;
    /* ASKED AFTER EVERY RECEIVE WINDOW, so a command heard in one can put a packet on the air
       before the radio stops. NULL for an app with no such command. */
    app_func_exec_trigger_t func_exec_trigger;
    app_func_control_app_t func_control_app;
    app_func_exec_final_t func_exec_final;
    app_func_fail_t func_fail;
} app_descr_t;

extern const app_descr_t *app_spec;

/* THE APPLICATION'S CONTROL HANDLER, reached at CALL time through the descriptor -- which is what
   lets an app define it after this template is included. A node whose app has none answers UNKNOWN,
   which is what the node layer counts and reports, and is the correct answer: the key belongs to an
   application that is not this one. */
static iotdata_node_control_result_t _iapp_control_app(__attribute__((unused)) const uint16_t station, const uint8_t key, const uint8_t *const val, const uint8_t vlen, const uint32_t now_ms, const char **const reason) {
    return (app_spec != NULL && app_spec->func_control_app != NULL) ? app_spec->func_control_app(&app_state, &_iapp_operating.node, key, val, vlen, now_ms, reason) : IOTDATA_NODE_CONTROL_RESULT_UNKNOWN;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef CONSOLE_DRAIN_MS
#if D_BUILD_RELEASE
#define CONSOLE_DRAIN_MS 0 /* a release image: logging is compiled out, nothing to drain */
#else
#define CONSOLE_DRAIN_MS 100 /* let the console flush before deep sleep    */
#endif
#endif
/* THE TWO COMMANDS THE CONTRACT ABOVE PROMISES, SUPPLIED BY THIS TEMPLATE (2026-12-03).
 *
 * The app-descriptor comment says a node with nothing of its own to offer "still gets `help`,
 * `vers`, `stat`, `conf` and `sett`". IT DID NOT. `conf` and `sett` are not platform built-ins --
 * iotdata_node_console.h registers four (`vers`, `stat`, `logl`, `boot`) plus `help` -- they are
 * per-app macros, and a template-built sensor passes NO app table at all. So a freshly flashed
 * sensor came up with a working console that could report its version and nothing else, which is
 * the same unserviceable node the console work was meant to end, one layer further in.
 *
 * MEASURED, NOT REASONED: `esp32-tool command -r vers` answered in full while `sett` replied
 * `unknown command 'sett'`.
 *
 * SUPPLIED HERE RATHER THAN ASKED OF EACH APP, because asking is what failed: this template is
 * already the thing that calls both attach functions, so attaching a console whose verb nobody
 * registered was attaching to nothing. An app's own commands come after, so an app may not quietly
 * shadow `sett` -- iotdata_node_console_init() reports a duplicate, and the FIRST wins. */
#ifndef IAPP_CONSOLE_MAX
#define IAPP_CONSOLE_MAX 16
#endif
static iotdata_node_console_t _iapp_console[IAPP_CONSOLE_MAX];
static size_t _iapp_console_count = 0;

/* THE BUILDER THE SUBJECT VERBS READ THROUGH -- the same iotdata_node_build() a request off the air
   reaches, so `vari` at the console and `vari` over the radio cannot answer differently. No
   selection is passed because no verb takes one; see iotdata_node_console_subject.h. */
static int _iapp_console_subject_build(const uint8_t subject, uint8_t *const buf, const size_t size) {
    return iotdata_node_build(&_iapp_operating.node, subject, buf, size, NULL, 0, NULL);
}

/* THE RADIO AND NOTHING ELSE, for `diag send`. lora_write_complete with wait_complete, which is
   what this template's own transmits use -- a sleepy node must not begin powering down with a frame
   still going out, and a measurement that raced the sleep would be measuring the sleep. */
static bool _iapp_diag_inject(const uint8_t *const raw, const size_t len) {
    return lora_write_complete(raw, len, /*wait_complete=*/true) == ESP_OK;
}

static void _iapp_console_build(const iotdata_node_console_t *const app, const size_t app_count) {
    static const iotdata_node_console_t platform[] = {
        IOTDATA_NODE_SETTINGS_CONSOLE_COMMAND, IOTDATA_NODE_CONFIG_CONSOLE_COMMAND, IOTDATA_NODE_REPORT_CONSOLE_COMMAND, IOTDATA_NODE_RUNTIME_CONSOLE_COMMAND, IOTDATA_NODE_DIAGNOSTICS_CONSOLE_COMMAND, IOTDATA_NODE_SUBJECT_CONSOLE_COMMANDS,
    };
    /* ATTACHED HERE AND NOT AT INIT, because here is where the node is already known: this is the
       template, so every application built on it gets `node stat` without writing a line. */
    iotdata_node_console_runtime_attach(&_iapp_operating.node);
    iotdata_node_diagnostics_inject_set(_iapp_diag_inject); /* `diag send`: bytes straight at the radio, for measuring what crosses */
    _iapp_console_count = 0;
    for (size_t i = 0; i < sizeof platform / sizeof platform[0] && _iapp_console_count < IAPP_CONSOLE_MAX; i++)
        _iapp_console[_iapp_console_count++] = platform[i];
    for (size_t i = 0; app != NULL && i < app_count; i++) {
        if (_iapp_console_count >= IAPP_CONSOLE_MAX) {
            ESP_LOGE(__tag_iapp, "console: %u app command(s) DROPPED -- raise IAPP_CONSOLE_MAX", (unsigned)(app_count - i));
            break;
        }
        _iapp_console[_iapp_console_count++] = app[i];
    }
}

/* WHETHER THE CONSOLE COMES UP AT ALL, and the only concession a battery gets (2026-11-26).
 *
 * THE CONSOLE IS MANDATORY ON THE NODE PLATFORM NOW. It used to be each application's business, and
 * the result was predictable: this template has included d_console_esp32.h and drained the console
 * before every sleep since it was written, while never once initialising or polling one -- so every
 * sensor built from it had no console at all, and no way to be configured. A node you cannot talk to
 * is not a cheaper node, it is an unserviceable one.
 *
 * DEBUG BRINGS IT UP ON EVERY WAKE; a RELEASE image brings it up only after a reset a HOST caused --
 * a hard power-on or a USB reset -- because those are the only resets somebody is standing there
 * for. A deep-sleep wake in the field brings up nothing. The gate is `restarted` in iapp_init(),
 * which this template already computed for the diagnostics, and the debug/release split is the one
 * CONSOLE_DRAIN_MS above already uses. */
/* HOW LONG THE CONSOLE IS POLLED WHEN IT COMES UP, before the cycle proper begins.
 *
 * WITHOUT THIS A MANDATORY CONSOLE IS STILL UNREACHABLE, which is a thing we measured rather than
 * reasoned about: the only loop this template runs while awake is the receive-window loop, whose
 * condition is iotdata_node_window_active(). So the console is polled only inside a receive window,
 * and a deployed sensor's STORED interval is six hours -- six tries over ninety seconds at a
 * freshly-flashed sensor's console got nothing at all, with the port present throughout.
 *
 * THIS IS THE MOMENT A SLEEPY NODE IS RELIABLY REACHABLE, and it is the only one: a host has just
 * reset it and is standing there. Two seconds is the cost, paid on every boot the gate above
 * admits -- so a field node waking from deep sleep in a release image pays nothing at all.
 *
 * ONE LINE IS ENOUGH TO CONFIGURE A NODE: a reset followed by `sett version on-period:1m` lands
 * through the ordinary dispatch and the ordinary vocabulary, with nothing special about either. A
 * multi-command interactive session needs the device held awake, which is `lock acquire` and comes
 * next; this is the half that makes a sensor serviceable at all. */
#ifndef IOTDATA_CONSOLE_STARTUP_MS
#define IOTDATA_CONSOLE_STARTUP_MS 2000
#endif
#ifndef IOTDATA_CONSOLE_EXTERNAL_RESETS_ONLY
#if D_BUILD_RELEASE
#define IOTDATA_CONSOLE_EXTERNAL_RESETS_ONLY 1
#else
#define IOTDATA_CONSOLE_EXTERNAL_RESETS_ONLY 0
#endif
#endif
#ifndef BROWNOUT_SLEEP_MS
#define BROWNOUT_SLEEP_MS 300000u /* the brownout guard's sleep, for an app with no sleep of its own */
#endif
#ifndef RECEIVE_POLL_MS
#define RECEIVE_POLL_MS 10 /* polling during the recieve window */
#endif
#ifndef RESTART_MS
#define RESTART_MS 30000 /* duration of restart on failure */
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static void _iapp_node_status(__attribute__((unused)) const uint16_t station, iotdata_node_status_t *const out) {
    const iapp_operating_t *const s = iapp_state.operating;
    out->uptime_s = (uint32_t)(hw_time_ms() / 1000);
    out->reason = iotdata_node_reason_reset();
    out->has_heap = true;
    out->heap_free_bytes = (uint32_t)esp_get_free_heap_size();
    out->heap_min_bytes = (uint32_t)esp_get_minimum_free_heap_size();
    out->has_restarts = true;
    out->restarts = (uint16_t)s->restarts;
    /* COMMANDS THIS NODE DECLINED (I.26), read from the node layer's own counter rather than kept a
       second time here -- the counter is the one that already knows, and a parallel count is the
       thing I.28 exists to stop. Sent even at zero: an operator needs the DENOMINATOR, and a test
       that wants to say "exactly one was refused" cannot say it against a key that disappears. */
    iotdata_node_counters_t c;
    iotdata_node_counters(&iapp_state.operating->node, &c);
    out->has_refused = true;
    out->refused = c.refused;
    if (s->battery_present && s->battery_mv > 0) {
        out->has_supply = true;
        out->supply_mv = (uint16_t)s->battery_mv;
    }
}

/* EVERY OUTBOUND FRAME, recorded here because this is the ONE place they all pass: the node layer
   transmits through this callback, the startup reports do, and so does an advert riding on a data
   packet. The station and the sequence come out of the frame's own header rather than from the
   node, so what is recorded is what went on the air and not what we meant to send. */
static bool _iapp_node_transmit(const uint8_t *const packet, const size_t len) {
    /* OFF THE AIR ON PURPOSE (iotdata_node_offline.h), so that a pair of other nodes can be read
       without this one's reports and offers interleaved through the log. It is withheld HERE, at the
       one place a frame reaches the radio, rather than at each of the dozen callers that build one:
       a silence enforced per caller is a silence with a hole in it, and the hole is whichever path
       got added last.
       REPORTED AS A SUCCESSFUL SEND, which is the one subtle part. The node did everything asked of
       it and the frame did not fly for a reason this node chose -- so the callers' accounting stays
       truthful about their own behaviour, and the withheld count (`diag offline`) is where the air's
       truth lives. Returning false here would have every caller log a transmit FAILURE and several
       of them retry, which would be a fault injected rather than a node made quiet. */
    if (iotdata_node_offline_withholds((uint32_t)hw_time_ms()))
        return true;
    const bool ok = lora_write_complete(packet, len, /*wait_complete=*/true) == ESP_OK;
    if (len >= IOTDATA_MIN_PACKET_SIZE)
        iotdata_node_diagnostics_frame_tx((uint16_t)(((uint16_t)(packet[0] & 0x0F) << 8) | packet[1]), (uint16_t)(((uint16_t)packet[2] << 8) | packet[3]), packet, len, ok ? IOTDATA_NODE_BB_FT_SENT : IOTDATA_NODE_BB_FT_FAILED, 0);
    return ok;
}

static int _iapp_node_config_build(uint8_t *const buf, const size_t size, iotdata_node_partial_t *const partial, const uint8_t *const sel, const size_t sellen) {
    return iotdata_node_config_encode(buf, size, partial, sel, sellen);
}
static int _iapp_node_config_build_written(uint8_t *const buf, const size_t size) {
    return iotdata_node_config_encode_written(buf, size);
}
static bool _iapp_node_config_apply(const uint8_t *const buf, const size_t len, bool *const reboot_out) {
    return iotdata_node_config_apply(buf, len, &iapp_state.running->datastore, reboot_out);
}

/* EVERY ROW BACK TO ITS DEFAULT, AND WRITTEN DOWN. Not routed through `_apply` above: a reset is
   not a write, so there is no frame to build, nothing to stage and nothing to validate -- and
   defaulting in RAM without the save would be a reset the next boot undoes. */
static bool _iapp_node_config_reset(void) {
    iotdata_node_config_defaults();
    return iotdata_node_config_save(&iapp_state.running->datastore);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* TOLD BEFORE THE SLEEP, NOT AFTER IT, because after a deep sleep there is no "after": the chip
 * reboots. `awake_ms + sleep_ms` is the whole cycle, which is what the receive window has always
 * been told; the SCHEDULE is told only the sleep, because the ticks during the wake already
 * accounted for the awake part and counting it twice would drift the cadence by the duty ratio. */
static void iapp_cycle_elapsed(iapp_state_t *const as, const uint32_t awake_ms, const uint32_t sleep_ms) {
    (void)iotdata_node_window_advance(&as->operating->node, awake_ms + sleep_ms);
    iotdata_node_schedule_elapsed(&as->operating->node, sleep_ms);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static uint32_t iapp_sleep_remaining(iapp_state_t *const as, const uint32_t start_ms, const uint32_t period_ms) {
    if (period_ms == 0)
        return 0;
    if (as->running->cycle_due_ms == 0)
        as->running->cycle_due_ms = start_ms; /* first cycle anchors the grid where it woke */
    as->running->cycle_due_ms += period_ms;
    int32_t remain = (int32_t)(as->running->cycle_due_ms - hw_time_ms());
    while (remain <= 0) { /* overran: give up this slot, keep the phase */
        as->running->cycle_due_ms += period_ms;
        remain = (int32_t)((uint32_t)remain + period_ms);
    }
    return (uint32_t)remain;
}

static uint64_t iapp_sleep_remaining_rtc(iapp_operating_t *const o, const uint32_t start_ms, const uint32_t period_ms) {
    const uint64_t period_us = (uint64_t)period_ms * 1000u, now_us = esp_rtc_get_time_us();
    if (o->cycle_due_rtc_us == 0u || o->cycle_due_rtc_us > now_us + period_us)
        o->cycle_due_rtc_us = now_us - (uint64_t)(hw_time_ms() - start_ms) * 1000u; /* anchor where this cycle began */
    o->cycle_due_rtc_us += period_us;
    while (o->cycle_due_rtc_us <= now_us) /* overran: give up this slot, keep the phase */
        o->cycle_due_rtc_us += period_us;
    return o->cycle_due_rtc_us - now_us;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static void iapp_node_receive(iapp_state_t *const as) {
    iotdata_node_t *const n = &as->operating->node;

    ESP_LOGI(__tag_iapp, "receive: window opened for %us (station=%03" PRIX16 ")", (unsigned)IOTDATA_NODE_RECEIVE_WINDOW_S, iotdata_node_station(n));
    iotdata_node_window_begin(n, (uint32_t)hw_time_ms());
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    bool reboot = false;
    unsigned frames = 0, acted = 0;
    /* THE WINDOW, OR ANYTHING THAT FORBIDS SLEEP, WHICHEVER OUTLASTS THE OTHER. Staying in THIS loop
       rather than spinning somewhere else is the point: every pass still ticks diagnostics, still
       reads the radio, still advances a content transfer. A node held awake by a transfer that then
       could not progress that transfer would be held awake for nothing. */
    for (uint32_t now_ms = (uint32_t)hw_time_ms(); iotdata_node_window_active(n, now_ms) || iotdata_node_sleep_inhibited(now_ms, NULL); now_ms = (uint32_t)hw_time_ms()) {
        iotdata_node_diagnostics_tick(now_ms); /* clock + canary, and a DUMP that arrived in this window drains inside it */
        if (as->running->console_up)
            iotdata_node_console_tick(now_ms); /* a line typed at the console is read HERE, like any other input */
        _iapp_content_event(iotdata_node_content_tick(&_iapp_content, now_ms));
        /* THE CONTINUOUS CLOCK, BEFORE THE TICK that may stamp a row. Fed here rather than once at
           boot because an offer heard in this window must be dated against a clock that has moved
           since -- a stale one would make every row in a long window look the same age. */
        iotdata_node_content_manifests_clock(&_iapp_offers, iotdata_node_schedule_clock_ms(n));
        (void)iotdata_node_content_manifests_tick(&_iapp_offers, &_iapp_content, now_ms);
        /* AND THE TRANSFER, WHICH ONLY MOVES HERE. This is the only loop on this device class that
           holds the node with its radio up, so it is the only place a re-ask can be sent or an
           answer heard -- see _iapp_content_inhibits_sleep for why the sleep path is not an
           alternative. */
        _iapp_content_transfer_tick(now_ms);
        int len = 0, rssi_dbm = 0;
        if (lora_read(as->running->packet_buffer, sizeof(as->running->packet_buffer), &len, &rssi_dbm, 0) == ESP_OK && len > 0) {
            frames++;
            const bool took = iotdata_node_on_frame(n, as->running->packet_buffer, (size_t)len, now_ms, &reboot);
            acted += took ? 1 : 0;
            /* EVERY FRAME HEARD IN THIS WINDOW, with its RSSI and its first bytes. The verdict is
               only as fine as this layer can tell: on_frame returns one bool, so a frame addressed
               to somebody else, one that would not decode, and one carrying nothing we handle are
               all HEARD here. The node's own ND records say which of those it was -- and a finer
               verdict needs on_frame to report one, which is a signature change and a decision. */
            if (len >= IOTDATA_MIN_PACKET_SIZE)
                iotdata_node_diagnostics_frame_rx((uint16_t)(((uint16_t)(as->running->packet_buffer[0] & 0x0F) << 8) | as->running->packet_buffer[1]),
                                                  (uint16_t)(((uint16_t)as->running->packet_buffer[2] << 8) | as->running->packet_buffer[3]), (int16_t)rssi_dbm, as->running->packet_buffer, (size_t)len,
                                                  took ? IOTDATA_NODE_BB_FR_DECODED : IOTDATA_NODE_BB_FR_HEARD);
            else
                iotdata_node_diagnostics_frame_rx(0, 0, (int16_t)rssi_dbm, as->running->packet_buffer, (size_t)len, IOTDATA_NODE_BB_FR_MALFORMED);
        }
        hw_delay_ms_yieldable(RECEIVE_POLL_MS); /* yield and pat the watchdog: the window is long by MCU standards */
        /* AND THE NODE GETS ITS OWN CYCLE BACK, which is the half of "held awake" that is easy to
         * forget. This loop is entered ONCE per cycle, so an inhibitor that holds it keeps it --
         * and a 5 KB transfer holds it for minutes, across every reading and every report the node
         * was supposed to send. A sensor that stops reporting because it is busy fetching has
         * traded its whole purpose for a file.
         *
         * SO A HOLD YIELDS AT THE CYCLE BOUNDARY: once the WINDOW itself is over and the only thing
         * keeping us here is an inhibitor, the loop returns as soon as the next cycle is due. The
         * outer loop then measures, transmits and reports as usual -- and comes straight back in,
         * because `receive` there is true while a transfer is active. The transfer resumes where it
         * stopped; the grid is kept; nothing is starved.
         *
         * `cycle_due_ms` IS THE GRID AND NOT A TIMER, which is why it is the right signal: it is
         * the absolute instant the next cycle is owed, kept in phase by iapp_sleep_remaining() even
         * when a cycle overruns. Comparing against it therefore borrows the node's real cadence
         * rather than inventing a second one that could drift against it.
         *
         * THE WINDOW IS NEVER CUT SHORT: this only applies once window_active() is already false.
         * A receive window is a promise made to other stations in RECEIVE reports, and a node that
         * closed one early to go and do its own work would be unreachable exactly when it had said
         * it was listening. */
        if (as->running->cycle_due_ms != 0u && !iotdata_node_window_active(n, now_ms) && (int32_t)(as->running->cycle_due_ms - now_ms) <= 0) {
            ESP_LOGI(__tag_iapp, "receive: yielding a held window -- this cycle is due, and the hold resumes after it");
            break;
        }
    }
    iotdata_node_window_end(n);
    ESP_LOGI(__tag_iapp, "receive: window closed (%u frame(s) heard, %u for us)", frames, acted);
    /* AND THE RADIO'S OWN TALLY, once a window, because a sensor has no console and no ctrl channel
       and its serial log is the only thing a run collects. Cumulative since boot, so a reader takes
       the difference across a transfer -- and the FAULTS ARRIVE WITH THEIR DENOMINATOR, which is
       the whole point: "6 fragments" is an anecdote, "6 in 1_400 reads" is a measurement. */
    {
        char radio[160];
        ESP_LOGI(__tag_iapp, "%s", lora_rx_health_str(radio, sizeof(radio)));
    }

    if (reboot) {
        ESP_LOGW(__tag_iapp, "node: REBOOT commanded -- restarting");
        iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_STOP, 0);
        iotdata_node_diagnostics_flush();
        hw_delay_ms_yieldable(CONSOLE_DRAIN_MS);
        esp_restart();
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static void iapp_fail(iapp_state_t *const as) {

    const app_descr_t *const ad = app_spec;

    if (ad->func_fail)
        ad->func_fail(&app_state, &as->operating->node);

    // don't close the datastore or do anything: we don't know what kind of bad situation the app is in
    ESP_LOGE(__tag_iapp, "failure, restarting in %ds", RESTART_MS);
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_STOP, 0);
    hw_delay_ms_yieldable(RESTART_MS);
    esp_restart();
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* The node layer's boot lines, in this application's logging -- see iotdata_node_platform_print_fn.
   PLATFORM_LOG_* is an ordered ceiling (ERROR 1 < WARN 2 < INFO 3). */
static void _iapp_platform_print(const platform_log_level_t level, const char *const what, const char *const detail) {
    if (level <= PLATFORM_LOG_WARN)
        ESP_LOGW(__tag_iapp, "%s: %s", what, detail);
    else
        ESP_LOGI(__tag_iapp, "%s: %s", what, detail);
}

/* THE FITTED-HARDWARE PROBE, cold boot only, called through the caps hook. `battery_present` is this
   template's own fact about the same probe, and the descriptor's func_init_rtc is the one place an
   application built on this template adds capabilities of its own. */
static void _iapp_platform_caps(iotdata_node_version_caps_t *const caps) {
    iapp_state.operating->battery_present = BATTERY_PROBE ? battery_probe() : false;
    if (app_spec->func_init_rtc)
        (void)app_spec->func_init_rtc(&app_state, &iapp_state.operating->node, caps);
}

static bool iapp_init(iapp_state_t *const as) {

    const app_descr_t *const ad = app_spec;

    const esp_reset_reason_t reset_reason = esp_reset_reason();
    const bool restarted = (reset_reason != ESP_RST_DEEPSLEEP);

    if (!iotdata_node_platform_diagnostics_begin(_iapp_emit_log))
        ESP_LOGW(__tag_iapp, "diag: the recorder did not start");
    /* AND WHERE A TRACE LINE GOES (`diag trace on`). Set beside the recorder because the two mount
       on the same pair of frame hooks, and set UNCONDITIONALLY -- the recorder failing to start
       says the blackbox has no store, which has nothing to do with whether somebody at a console
       wants to watch frames go past on a node they are debugging. */
    iotdata_node_trace_emitter(_iapp_emit_log);

    iotdata_node_t *const node = &as->operating->node;

    // capture reset reason
    if (restarted)
        as->operating->restarts++;

    const bool cold_boot = IOTDATA_NODE_PLATFORM_COLD_BOOT(as->operating, IAPP_STATE_MAGIC);
    const int16_t brownout_mv = cold_boot ? 0 : as->operating->battery_mv;
    if (cold_boot) {
        _RTC_DATA_INIT(as->operating, IAPP_STATE_MAGIC);
        iotdata_node_identity_t identity;
        iotdata_node_init(node, iotdata_node_station_from_mac(&identity), NULL, 0u); // station_id may be changed in persistence load
        char ibuf[IOTDATA_NODE_IDENTITY_STR_MAX + 1];
        if (identity.source == IOTDATA_NODE_IDENTITY_MAC)
            ESP_LOGI(__tag_iapp, "board: %s", iotdata_node_identity_str(ibuf, sizeof(ibuf), &identity));
        else
            ESP_LOGW(__tag_iapp, "board: %s", iotdata_node_identity_str(ibuf, sizeof(ibuf), &identity));
    }
    iotdata_node_attach(node, &as->running->node_config);

    // initial banner, before anything else
    char buffer[80] = { 0 };
    if (ad->func_init_log)
        ad->func_init_log(&app_state, node, buffer, sizeof(buffer));
    ESP_LOGI(__tag_iapp, "app :: %s :: variant: %s%s%s", ad->name, iotdata_vsuite_name(ad->variant), buffer[0] != '\0' ? ", details: " : "", buffer);
    ESP_LOGI(__tag_iapp, "boot: reset_reason=%d %s", (int)reset_reason, reset_reason_str(reset_reason));

    // deal with power reset issues
    if (reset_reason == ESP_RST_BROWNOUT && brownout_mv > 0) {
        power_startup(brownout_mv);
        ESP_LOGE(__tag_iapp, "boot: BROWNOUT -- the last reading before it was %dmV", (int)brownout_mv);
    }

    // THE BROWNOUT GUARD. A brownout is usually the radio's own transmit current pulling a weak supply
    // under, and carrying on would only transmit again: a reset loop. So straight back to deep sleep
    // for a cycle, no sensors and no radio, and the next ordinary wake tries again. The sequence is
    // left alone -- whether the frame that browned out ever went out is unknowable.
    if (reset_reason == ESP_RST_BROWNOUT) {
        uint32_t sleep_ms = 0;
        if (!ad->func_sleep || ad->func_sleep(&app_state, node, &sleep_ms, hw_time_ms(), 0, true) != IAPP_EV_OK || sleep_ms == 0)
            sleep_ms = BROWNOUT_SLEEP_MS;
        ESP_LOGE(__tag_iapp, "boot: BROWNOUT -- straight back to deep sleep for %" PRIu32 "ms, no sensors, no radio", sleep_ms);
        iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_SLEEP, iotdata_node_diagnostics_reason(sleep_ms / 1000));
        iotdata_node_diagnostics_flush();
        lora_hold();
        hw_delay_ms_yieldable(CONSOLE_DRAIN_MS);
        esp_deep_sleep((uint64_t)sleep_ms * 1000u); /* does not return */
    }

    // any app specific entry activities, failable
    if (ad->func_init_entry && ad->func_init_entry(&app_state, node, reset_reason) != IAPP_EV_OK)
        return false;

#if BATTERY_SELFTEST_MS > 0
    (void)battery_test(BATTERY_SELFTEST_MS);
#endif

    /* CAPABILITIES, THE FITTED-HARDWARE PROBE AND THE BANNER -- cold boot only for the first two.
       THIS IS WHY THE SHARED BOOT STEPS ARE TWO FUNCTIONS AND NOT ONE (2026-11-27): the recorder
       started sixty lines above, and between there and here sits the brownout guard, which can go
       straight back to deep sleep and NOT RETURN, plus the application's own entry hook and a
       battery selftest. See iotdata_node_platform.h. */
    if (!iotdata_node_platform_begin(&(const iotdata_node_platform_conf_t){
            .caps = &as->operating->caps,
            .caps_fn = _iapp_platform_caps,
            .cold_boot = cold_boot,
            .print_fn = _iapp_platform_print,
        }))
        return false;

    // protocol settings start from defaults with or without a store to load over them
    iotdata_node_settings_defaults(&as->running->node_settings, iotdata_node_station(&as->operating->node));

    // open the datastore and hydrate storage
    if (datastore_open(&as->running->datastore, "iotdata")) {
        iotdata_node_state_init(&as->running->node, &as->running->datastore, "state");
        /* THE OFFERS IMAGE IS REGISTERED HERE AND NOT WITH THE STORE IT BELONGS TO, because the
           order is load-bearing: iotdata_node_state_load() below fills every block that has been
           registered by the time it runs, and the content store is not set up until much further
           down this function. A block registered after the load would be left at its defaults and
           the node would silently forget every offer -- which is the bug this whole mechanism
           exists to fix, reintroduced by ordering. The table itself is restored FROM this image
           later, once there is a table to restore into. */
        if (!iotdata_node_state_insert(&as->running->node, IOTDATA_NODE_CONTENT_MANIFESTS_STATE_TAG, IOTDATA_NODE_CONTENT_MANIFESTS_STATE_VERSION, &_iapp_offers_image, sizeof(_iapp_offers_image), NULL))
            ESP_LOGW(__tag_iapp, "state: the offers table will not persist (no room) -- heard offers will not survive a sleep");
        /* THE WINDOW CADENCE, registered here for the ordering reason the comment above gives: a
           block registered after `state_load()` stays at its defaults, which for this one means the
           cold boot it exists to fix. Restored into the node a few lines below, once the load has
           run. */
        if (!iotdata_node_state_insert(&as->running->node, IOTDATA_NODE_WINDOW_STATE_TAG, IOTDATA_NODE_WINDOW_STATE_VERSION, &_iapp_window_image, sizeof(_iapp_window_image), NULL))
            ESP_LOGW(__tag_iapp, "state: the receive-window cadence will not persist (no room) -- a power cycle will cost a whole window interval of reachability");
        if (!iotdata_node_settings_attach(&as->running->node_settings, &as->running->node))
            ESP_LOGW(__tag_iapp, "state: persistence not available, protocol settings will not persist");
        if (!iotdata_node_bind(&as->operating->node, &as->running->node, IAPP_STATE_TAG))
            ESP_LOGW(__tag_iapp, "state: persistence binding failed");
        const bool restored = iotdata_node_state_load(&as->running->node);
        char sbuf[IOTDATA_NODE_STATE_STR_MAX + 1];
        ESP_LOGI(__tag_iapp, "state: persistence %s, %s", restored ? "restored" : "defaulted", iotdata_node_state_str(&as->running->node, sbuf, sizeof(sbuf)));
        if (!iotdata_node_state_fits(&as->running->node))
            ESP_LOGE(__tag_iapp, "state: the registered blocks do not fit -- NOTHING will persist");
        /* AND PUT THE CADENCE BACK, after the load and before anything advances it. Reported only
           when there is something to report: "restored 0ms" and "defaulted" are the same fact and
           the line would say nothing. */
        {
            const uint32_t were_ms = iotdata_node_window_persist_restore(&as->operating->node, &_iapp_window_image);
            if (were_ms != 0u)
                ESP_LOGI(__tag_iapp, "node: receive-window cadence restored at %" PRIu32 "ms into its interval", were_ms);
        }
        if (iotdata_node_station_restore(&as->operating->node, &as->running->node_settings))
            ESP_LOGI(__tag_iapp, "node: station=%" PRIu16 " restored from persisted settings", iotdata_node_station(&as->operating->node));
        if (!iotdata_node_config_load(&as->running->datastore))
            ESP_LOGI(__tag_iapp, "config: persistence empty, using defaults");
        if (!iotdata_node_config_batt_apply())
            ESP_LOGW(__tag_iapp, "battery: persisted profile refused, using the built-in one");
        if (ad->func_init_datastore && ad->func_init_datastore(&app_state, node, &as->running->datastore) != IAPP_EV_OK) {
            datastore_close(&as->running->datastore);
            return false;
        }
    } else
        ESP_LOGW(__tag_iapp, "state: persistence disabled (no datastore)");

    if (cold_boot) {
        for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT; t++)
            (void)t;
        /* ARMED ON THE COLD BOOT ONLY, which is what AT_STARTUP means on a node that deep-sleeps:
           this struct is RTC memory, so a wake is not a boot and must not re-announce. Entropy from
           the station and the clock, so a fleet that lost power together does not come back in one
           second -- see iotdata_node_schedule_begin(). */
        as->operating->schedule_begun = true;
        /* whatever the config rows and the restore wrote is already in what is being armed, and
           begin() resets all of its timing: taken and discarded, or the arm undoes itself */
        (void)iotdata_node_settings_dirty_take();
        iotdata_node_schedule_begin(&as->operating->node, (uint32_t)hw_time_ms(), (uint32_t)esp_random());
        ESP_LOGI(__tag_iapp, "startup: schedule armed, this node's place in the window is %ums (%s boot)", (unsigned)iotdata_node_schedule_jitter_ms(&as->operating->node), reset_reason == ESP_RST_USB ? "usb" : "cold");
    }

    // record power state
    if (cold_boot)
        power_describe(as->operating->battery_present);

    /* THE CONSOLE, AFTER THE DATASTORE AND THE SETTINGS, because `conf` and `sett` are the two
       commands anybody actually wants at one -- bringing it up before them would offer a console
       that cannot answer the questions it exists for. */
    as->running->console_up = (!IOTDATA_CONSOLE_EXTERNAL_RESETS_ONLY || restarted);
    if (as->running->console_up) {
        iotdata_node_settings_console_attach(&as->running->node_settings, &as->running->node);
        iotdata_node_config_console_attach(&as->running->datastore);
        iotdata_node_subject_console_attach(_iapp_console_subject_build);
        _iapp_console_build(ad->console, ad->console_count);
        iotdata_node_console_init(_iapp_console, _iapp_console_count);
        ESP_LOGI(__tag_iapp, "console: ready (try `help`), %u command(s), %u config entries", (unsigned)_iapp_console_count, (unsigned)IOTDATA_NODE_CFG_COUNT);
        /* AND POLL IT NOW, for IOTDATA_CONSOLE_STARTUP_MS -- see the note on that define. Nothing
           is special-cased here: this is the same iotdata_node_console_tick() the awake loop calls,
           run early because early is when anybody is listening. A line that arrives is dispatched
           through the ordinary table, so `sett`, `conf`, `vers` and an app's own commands all work
           without knowing they were typed at boot. */
        /* THIS WINDOW ENDS ON ITS CLOCK AND NOTHING EXTENDS IT -- which is a correction, made after
           the first version of the lock did extend it (2026-12-10). Holding the node HERE looks like
           the obvious place to honour a lock, and it is the wrong one: THE RADIO IS NOT UP YET at
           this point in the boot sequence, and this loop services nothing but the console. A node
           held here is awake, reachable, and deaf -- proved twice over on the bench, once when a
           locked sensor recorded no frame of ten fired at it, and once when `diag send` from a
           locked sensor came back `uart driver error` because it was writing to a UART that did not
           exist yet.
           THAT WOULD HAVE BROKEN THE CASE THE FACILITY IS FOR. The reasons to forbid sleep that are
           coming -- an OTA image being pulled, a content transfer in flight -- all need the RADIO,
           so a hold that excludes the radio holds the node awake for precisely nothing.
           SO THE LOCK IS HONOURED DOWNSTREAM INSTEAD, in the receive-window loop and at the sleep
           decision, both of which run with everything initialised. A lock taken here survives: it is
           a deadline in RAM, and the loop that can act on it is reached a few seconds later. The
           cost is that the console is unpolled across those seconds, which is a real gap and is why
           the system item polls for the console to come back rather than assuming it never left. */
        for (uint32_t until_ms = (uint32_t)hw_time_ms() + (uint32_t)IOTDATA_CONSOLE_STARTUP_MS; (int32_t)(until_ms - (uint32_t)hw_time_ms()) > 0;) {
            iotdata_node_console_tick((uint32_t)hw_time_ms());
            hw_delay_ms_yieldable(10);
        }
        if (iotdata_node_sleep_inhibited((uint32_t)hw_time_ms(), NULL))
            ESP_LOGI(__tag_iapp, "console: held by a lock taken at boot -- it takes effect at the receive window, where the radio is up");

    } else
        ESP_LOGD(__tag_iapp, "console: not brought up -- release image, and this was a deep-sleep wake");

    // the content store, last: it is the one thing here a sensor can do without, and on a node
    // that sleeps it is off unless a row says otherwise -- see the note by the config entries
    {
        const bool enabled = iotdata_node_config_bool(CONTENT_ENABLED);
        const d_filestore_t *const be = enabled ? filestore_esp32_mount(&_iapp_filestore) : NULL;
        iotdata_node_content_init(&_iapp_content, be);
        /* SO THE CONTENT MODULE CAN BE HEARD AT ALL -- see _iapp_emit_log. Set beside the store's
           own init, before anything can be asked of it, because the first thing a verb does is
           speak. */
        iotdata_node_content_emit_set(_iapp_emit_log);
        iotdata_node_content_control_init(&_iapp_content, NULL); /* no OTA device: not a target yet */
        iotdata_node_content_manifests_init(&_iapp_offers, be != NULL, iotdata_node_station(&as->operating->node));
        iotdata_node_content_control_offers_init(&_iapp_offers, NULL, NULL); /* cannot originate: see _iapp_node_content */
        /* AND WHAT IT WAS TOLD BEFORE IT WENT DOWN. The clock first, because the restore dates every
           row against it -- and after a DEEP SLEEP it is already carrying the accumulated span,
           since iotdata_node_t lives in _iapp_operating, which is RTC-held. That is what makes an
           offer's age survive a sleep exactly rather than approximately. */
        iotdata_node_content_manifests_clock(&_iapp_offers, iotdata_node_schedule_clock_ms(&as->operating->node));
        const int offers_back = iotdata_node_content_manifests_persist_restore(&_iapp_offers, &_iapp_offers_image, iotdata_node_schedule_clock_ms(&as->operating->node), (uint32_t)hw_time_ms());
        if (offers_back > 0)
            ESP_LOGI(__tag_iapp, "content: %d offer(s) remembered across the restart", offers_back);
        /* AND IT CAN FETCH, SINCE 2026-12-12. The node pointer first, because the requester needs a
           station and a sequence and the handlers it hangs off take no context. */
        _iapp_content_node = &as->operating->node;
        iotdata_node_content_control_fetch_init(_iapp_content_fetch);
        /* A TRANSFER FORBIDS SLEEP while it is running -- see the predicate's own note, including why
           it was briefly retired and put straight back. Registered unconditionally -- even where the
           store did not mount -- because the predicate answers from the transfer's own state, and a
           transfer cannot be active on a node that has no store: an inhibitor that exists only on
           the happy path is one nobody tests. */
        iotdata_node_sleep_inhibit_register(_iapp_content_inhibits_sleep);
        if (!enabled)
            ESP_LOGI(__tag_iapp, "content: disabled -- the store is not mounted");
        else if (be == NULL)
            ESP_LOGW(__tag_iapp, "content: no store -- the `storage` partition would not mount");
        else {
            /* A TRANSFER THAT WAS RUNNING WHEN WE WENT TO SLEEP COMES BACK FIRST -- I.54(b), and the
             * ORDER here is load-bearing in two directions.
             *
             * BEFORE `content_begin()`, because that function sweeps the store and reaps every
             * scratch nobody has claimed. Resuming first makes the insert live, and the sweep now
             * excludes the live one -- the exclusion and this ordering are one mechanism, and
             * reversing either reaps the bytes we are coming back for. (That is how the unit test
             * found it.)
             *
             * AND ONLY ON A WARM BOOT. `_iapp_insert_keep` is RTC_NOINIT, so on a cold boot it is
             * GARBAGE rather than zeroes -- hence the magic, and hence `cold_boot` being consulted
             * as well: two independent reasons to disbelieve it, because a resume driven by garbage
             * hands the store a scratch id belonging to somebody else's file.
             *
             * A FAILED RESUME IS NOT AN ERROR. The bytes may have been reaped by an earlier build,
             * the partition may have been reformatted, a brownout may have taken the RTC block. In
             * every case the object is simply fetched again, which costs airtime and cannot corrupt
             * anything -- the reason `insert_resume()` re-sums rather than trusting a retained crc. */
            if (!cold_boot && _iapp_insert_keep.magic == IAPP_INSERT_KEEP_MAGIC && iotdata_node_content_transfer_active(&_iapp_transfer)) {
                const iotdata_node_content_status_t rrc =
                    iotdata_node_content_insert_resume(&_iapp_content, _iapp_insert_keep.id, _iapp_insert_keep.scratch, _iapp_insert_keep.size, _iapp_insert_keep.crc, 0u, (uint32_t)hw_time_ms());
                if (rrc == IOTDATA_NODE_CONTENT_OK) {
                    uint32_t rid = 0u, rhave = 0u, rwant = 0u;
                    iotdata_node_content_insert_progress(&_iapp_content, &rid, &rhave, &rwant);
                    (void)iotdata_node_content_transfer_resume(&_iapp_transfer, (uint32_t)hw_time_ms());
                    ESP_LOGI(__tag_iapp, "content: %06" PRIx32 " RESUMED across the sleep at %" PRIu32 " of %" PRIu32 " byte(s)", rid, rhave, rwant);
                } else {
                    ESP_LOGW(__tag_iapp, "content: %06" PRIx32 " could not be resumed (%s) -- it will be fetched again", _iapp_insert_keep.id, iotdata_node_content_status_name(rrc));
                    _iapp_insert_keep.magic = 0u;
                    _iapp_transfer = (iotdata_node_content_transfer_t){ 0 };
                }
            } else if (_iapp_insert_keep.magic == IAPP_INSERT_KEEP_MAGIC || iotdata_node_content_transfer_active(&_iapp_transfer)) {
                /* HALF A STATE IS WORSE THAN NONE, so both halves go together. A cold boot reaches
                   here with garbage in one or both, and the store's own sweep takes the orphan. */
                _iapp_insert_keep.magic = 0u;
                _iapp_transfer = (iotdata_node_content_transfer_t){ 0 };
            }
            const int offered = iotdata_node_content_begin(&_iapp_content, (uint32_t)hw_time_ms());
            const int back = iotdata_node_content_manifests_restore(&_iapp_offers, &_iapp_content, (uint32_t)hw_time_ms());
            if (back > 0)
                ESP_LOGI(__tag_iapp, "content: %d offer%s restored from the store", back, (back == 1) ? "" : "s");
            uint32_t total = 0u, used = 0u;
            (void)filestore_esp32_info(&_iapp_filestore, &total, &used);
            ESP_LOGI(__tag_iapp, "content: %" PRIu32 " file(s), %d offered, %u owned, %" PRIu32 " of %" PRIu32 " bytes used", iotdata_node_content_count(&_iapp_content), offered, (unsigned)_iapp_content.owns, used, total);
        }
    }

    // any app specific final activities, failable
    if (ad->func_init_final && ad->func_init_final(&app_state, node, reset_reason) != IAPP_EV_OK)
        return false;

    return true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static bool iapp_sleep(iapp_state_t *const as, const uint32_t start_ms, bool deep) {

    const app_descr_t *const ad = app_spec;
    iotdata_node_t *const node = &as->operating->node;

    const uint32_t awake_ms = hw_time_ms() - start_ms;
    uint32_t sleep_ms = 0;
    /* AND IT IS ASKED BEFORE THE LIGHT/DEEP BRANCH, WHICH IS A FIX (2026-12-14).
     *
     * This block used to sit inside the `else` below, and the comment inside it claimed it was "the
     * one place every ordinary sleep passes through". It was not: the LIGHT sleep branch is directly
     * above and consulted nothing. **The bench builds NO_SLEEP_DEEP=1**, so the bench only ever
     * takes the light branch -- which means a console lock could not hold a node awake on the one
     * set of hardware every system test runs on, while working correctly on a release image.
     *
     * MEASURED, not reasoned: sensor2 with `lock 300` held logged `sleep light 30000ms` at 93.9s of
     * uptime, 206 seconds before that lock was due to expire. Found while checking whether a locked
     * sensor can be used as a radio-test sender (iotdata-testing/doc/radio.md).
     *
     * IT IS THE SAME SHAPE AS THE OFFERS-TABLE BUG: a bench-only build path that bypasses logic the
     * release path runs, so the bench can never find it and the comment above it says it cannot
     * happen. Hoisting is the whole fix -- both paths now ask, which is what the note already said.
     */
    {
        const char *why = NULL;
        bool waited = false;
        while (iotdata_node_sleep_inhibited((uint32_t)hw_time_ms(), &why)) {
            if (!waited) {
                ESP_LOGW(__tag_iapp, "sleep: NOT ALLOWED (%s) -- deferring", (why != NULL) ? why : "unnamed");
                waited = true;
            }
            /* THE SAME WORK THE AWAKE LOOP DOES: held awake and doing nothing is the one outcome
               nobody wants. The radio is already stopped by the cycle above on BOTH paths, so a node
               held here is deaf and a transfer can only stall -- see I.54. Ticking the transfer is
               what lets its own stall tolerance expire so this loop can end. */
            iotdata_node_diagnostics_tick((uint32_t)hw_time_ms());
            if (as->running->console_up)
                iotdata_node_console_tick((uint32_t)hw_time_ms());
            _iapp_content_event(iotdata_node_content_tick(&_iapp_content, (uint32_t)hw_time_ms()));
            _iapp_content_transfer_tick((uint32_t)hw_time_ms());
            hw_delay_ms_yieldable(10);
        }
        if (waited)
            ESP_LOGI(__tag_iapp, "sleep: allowed again -- sleeping as normal");
    }
    if (!deep) {
        if (ad->func_sleep && ad->func_sleep(&app_state, node, &sleep_ms, start_ms, awake_ms, false) != IAPP_EV_OK)
            return false;
        iapp_cycle_elapsed(as, awake_ms, sleep_ms);
        iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_SLEEP, iotdata_node_diagnostics_reason(sleep_ms / 1000));
        iotdata_node_diagnostics_flush();
        ESP_LOGI(__tag_iapp, "sleep light %" PRIu32 "ms (awake %" PRIu32 "ms) -- cycle %" PRIu32 ", tx=%" PRIu32 " errors=%" PRIu32, sleep_ms, awake_ms, as->operating->tx_cycles, as->operating->tx_count, as->operating->tx_errors);
        hw_delay_ms_yieldable(CONSOLE_DRAIN_MS);
        hw_delay_ms_yieldable(iapp_sleep_remaining(as, start_ms, awake_ms + sleep_ms));
    } else {
        /* THE LOCK IS CONSULTED ABOVE, before this branch -- see the note there. It used to be asked
           HERE, in this branch only, under a comment claiming it was "the one place every ordinary
           sleep passes through"; the light branch above was the counter-example and the bench only
           ever takes that one. Both paths now ask, once, before either runs, so the arithmetic in
           func_sleep is still computed only once the node is actually free to go.

           NOT ON THE BROWNOUT PATH, DELIBERATELY, and that is still true of the hoisted block. The
           other esp_deep_sleep() in this file is the brownout guard, and that sleep means the supply
           is already failing. Honouring a console lock there would hold a node awake precisely when
           staying awake is what harms it -- so a brownout sleeps through a lock, and the lock
           expires on its own while it does. */
        if (ad->func_sleep && ad->func_sleep(&app_state, node, &sleep_ms, start_ms, awake_ms, true) != IAPP_EV_OK)
            return false;
        iapp_cycle_elapsed(as, awake_ms, sleep_ms);
        iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_SLEEP, iotdata_node_diagnostics_reason(sleep_ms / 1000));
        iotdata_node_diagnostics_flush();
        lora_hold();
        datastore_close(&as->running->datastore);
        const uint64_t deep_us = iapp_sleep_remaining_rtc(as->operating, start_ms, awake_ms + sleep_ms);
        ESP_LOGI(__tag_iapp, "sleep deep %" PRIu32 "ms (awake %" PRIu32 "ms) -- cycle %" PRIu32 ", tx=%" PRIu32 " errors=%" PRIu32, (uint32_t)(deep_us / 1000u), awake_ms, as->operating->tx_cycles, as->operating->tx_count,
                 as->operating->tx_errors);
        hw_delay_ms_yieldable(CONSOLE_DRAIN_MS);
        const uint64_t drain_us = (uint64_t)CONSOLE_DRAIN_MS * 1000u;
        esp_deep_sleep(deep_us > drain_us ? deep_us - drain_us : deep_us); /* does not return */
    }
    return true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE SCHEDULE, ONCE PER WAKE, and only while the radio is up: a report built for a radio that
 * will not take it is a refusal, which the schedule handles -- but on a battery there is no reason
 * to build one at all.
 *
 * SEVERAL PER WAKE, which the always-on nodes do not do. The scheduler emits ONE report per tick by
 * design, because at 2.4kbps a loop is a node colliding with itself, and a gateway or a relay has
 * its own main loop to spread them over. A sensor has no main loop: it wakes, does its business and
 * goes back to sleep for twenty minutes, so a startup burst of two would take forty. The inter-frame
 * gap this already had is what makes it safe, and it is now the spacing between ticks rather than
 * between the frames of one tick.
 *
 * MODULE NOTIFICATIONS FIRST, so a settings write that arrived in the last wake's receive window is
 * reported in this one rather than the next. */
static void iapp_startup_reports(iapp_state_t *const as, const bool lora_started) {
    iapp_operating_t *const o = as->operating;
    if (!lora_started)
        return;
    const uint32_t now_ms = (uint32_t)hw_time_ms();
    const uint32_t moved = iotdata_node_settings_dirty_take();
    if (moved != 0u) {
        /* the subjects a write touched start their timing again: see schedule_rules_changed */
        iotdata_node_schedule_rules_changed(&o->node, moved, now_ms);
        iotdata_node_schedule_changed(&o->node, IOTDATA_NODE_TLV_SETTINGS, 0, now_ms);
    }
    iotdata_node_status_persist_tick(&o->node, &as->running->node, now_ms);
    for (int i = 0; i < IOTDATA_NODE_SETTINGS_REPORT_MAX; i++) {
        /* WHAT WENT, SAID OUT LOUD, because on this device class the log is the only instrument
           there is: a sensor has no console to ask. The loop this replaced logged every report and
           every failure, and dropping that would have made a schedule nobody can observe. */
        const uint16_t before = iotdata_node_sequence(&o->node);
        if (!iotdata_node_schedule_tick(&o->node, (uint32_t)hw_time_ms()))
            break;
        ESP_LOGI(__tag_iapp, "schedule: reported (sequence %" PRIu16 " -> %" PRIu16 ")", before, iotdata_node_sequence(&o->node));
        hw_delay_ms_yieldable(STARTUP_REPORT_GAP_MS);
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static bool iapp_exec(iapp_state_t *const as) {

    const app_descr_t *const ad = app_spec;
    iotdata_node_t *const node = &as->operating->node;

    do {
        const uint32_t start_ms = hw_time_ms();

        /* OR A TRANSFER IS RUNNING, which is what makes the yield above safe to take: the window
           loop is where a transfer lives, so a cycle that did not open one would abandon it to its
           stall tolerance. Written here rather than inside window_pending() because it is this
           application's reason for wanting the radio, not a fact about the protocol's windows --
           and the window itself is still only BEGUN when one was genuinely pending. */
        const bool receive = iotdata_node_window_pending(&as->operating->node) || iotdata_node_content_transfer_active(&_iapp_transfer);

        const int16_t battery_mv_was = as->operating->battery_mv;
        battery_reading_t battery_reading = { 0 };
        const battery_reading_t *battery = NULL;
        if (as->operating->battery_present && battery_begin()) {
            if (battery_read(&battery_reading, &as->operating->battery_mv))
                battery = &battery_reading;
            else
                ESP_LOGE(__tag_iapp, "battery: unable to read");
            battery_end();
        }

        size_t transmit = 0;
        iapp_event_t ev = ad->func_exec_packet != NULL
                              ? ad->func_exec_packet(&app_state, node, as->operating->tx_cycles, as->operating->battery_present, battery, battery_mv_was, as->running->packet_buffer, sizeof(as->running->packet_buffer), receive, &transmit)
                              : IAPP_EV_OK;
        if (ev == IAPP_EV_FAIL)
            return false;
        as->operating->tx_cycles++;

        /* IS ANYTHING DUE -- asked of the schedule rather than of a bitmap, so a periodic rule is
           as good a reason to power the radio as a startup one. Which it was not before: the old
           bitmap only ever held the startup burst, so a sensor could not have had a periodic node
           report at all, whatever its settings said. */
        const bool announce = iotdata_node_schedule_due(node, (uint32_t)hw_time_ms());
        if (transmit || receive || announce) {
            if (!as->operating->lora_present) {
                lora_config_t lora_cfg;
                iotdata_node_config_lora_apply(&lora_cfg);
                esp_log_level_set(__tag_device_e22900t22, lora_cfg.debug ? ESP_LOG_DEBUG : ESP_LOG_INFO);
                as->operating->lora_present = lora_setup(&lora_cfg) == ESP_OK;
            }
            const bool lora_started = as->operating->lora_present && lora_start() == ESP_OK;
            if (!lora_started)
                ESP_LOGE(__tag_iapp, "lora: start failed, no transmissions this cycle");
            if (transmit) {
                if (lora_started && lora_write_complete(as->running->packet_buffer, transmit, /*wait_complete=*/true) == ESP_OK) {
                    ESP_LOGI(__tag_iapp, "packet: transmit success (%zu bytes)", transmit);
                    iotdata_node_sequence_used(&as->operating->node);
                    as->operating->tx_count++;
                } else {
                    ESP_LOGE(__tag_iapp, "packet: transmit failed (%zu bytes)", transmit);
                    as->operating->tx_errors++;
                    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_ERROR, iotdata_node_diagnostics_reason(as->operating->tx_errors));
                }
            }
            if (announce)
                iapp_startup_reports(as, lora_started); /* after the data packet, before listening */
            if (lora_started && receive) {
                iapp_node_receive(as);
                /* A COMMAND HEARD IN THAT WINDOW MAY WANT A PACKET NOW, and this is the only place
                   it can have one: the cycle's own reading went out above, BEFORE the window, and
                   the radio stops two lines below. The app owns what a trigger means and whether
                   one is pending; the template only asks. */
                if (ad->func_exec_trigger != NULL) {
                    size_t triggered = 0;
                    if (ad->func_exec_trigger(&app_state, node, as->running->packet_buffer, sizeof(as->running->packet_buffer), &triggered) && triggered > 0) {
                        if (lora_write_complete(as->running->packet_buffer, triggered, /*wait_complete=*/true) == ESP_OK) {
                            ESP_LOGI(__tag_iapp, "packet: transmit success on request (%zu bytes)", triggered);
                            iotdata_node_sequence_used(&as->operating->node);
                            as->operating->tx_count++;
                        } else {
                            /* COUNTED AS AN ERROR LIKE ANY OTHER TRANSMIT, and recorded, because an
                               operator who asked for a reading and got nothing needs the node's own
                               account of why -- this is the one transmit on the node that somebody
                               is waiting for. */
                            ESP_LOGE(__tag_iapp, "packet: transmit failed on request (%zu bytes)", triggered);
                            as->operating->tx_errors++;
                            iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_ERROR, iotdata_node_diagnostics_reason(as->operating->tx_errors));
                        }
                    }
                }
            }
            if (lora_started)
                lora_stop();
        }

        ev = ad->func_exec_final != NULL ? ad->func_exec_final(&app_state, node, start_ms) : IAPP_EV_OK;
        if (ev == IAPP_EV_FAIL)
            return false;
        /* THE IMAGE IS MADE CURRENT IMMEDIATELY BEFORE THE WRITE, and nothing is "touched": this
           node's flush is write-through and runs every cycle, so the only thing that could go wrong
           is writing a stale image -- which packing here makes impossible. A relay or a gateway,
           whose state is written on a deferred tick, uses persist_sync() and touch() instead. */
        (void)iotdata_node_content_manifests_persist_pack(&_iapp_offers, &_iapp_offers_image);
        iotdata_node_window_persist_pack(&as->operating->node, &_iapp_window_image);
        iotdata_node_state_flush(&as->running->node);
        if (ev == IAPP_EV_SLEEP_LIGHT || ev == IAPP_EV_SLEEP_DEEP) {
            if (!iapp_sleep(as, start_ms, ev == IAPP_EV_SLEEP_DEEP))
                return false;
        } else
            /* A CYCLE THAT DID NOT SLEEP still took time -- and the SCHEDULE already has it, because
               the platform clock ran through all of it and the ticks picked it up. Only the window
               needs telling, which is why the sleep span here is zero. */
            iapp_cycle_elapsed(as, hw_time_ms() - start_ms, 0u);

        esp_task_wdt_reset();

    } while (true);

    return true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

void app_main(void) {

    setbuf(stdout, NULL);

    const esp_err_t wdt_err = esp_task_wdt_add(NULL);
    if (wdt_err != ESP_OK)
        ESP_LOGE(__tag_iapp, "task watchdog: subscribe failed: %s", esp_err_to_name(wdt_err));
    else
        ESP_LOGI(__tag_iapp, "task watchdog: subscribed (timeout=%ds)", CONFIG_ESP_TASK_WDT_TIMEOUT_S);

    iapp_state_t *const as = &iapp_state;

    if (!iapp_init(as) || !iapp_exec(as))
        iapp_fail(as);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
