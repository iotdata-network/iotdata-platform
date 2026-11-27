#ifndef D_FIRMWARE_ESP32_H
#define D_FIRMWARE_ESP32_H

// ------------------------------------------------------------------------------------------------------------------------
// d_firmware_esp32.h -- the running slot, the bootloader's verdict on it, and rollback, on an esp32.
//
// Everything here is esp_ota_* and esp_partition_* and nothing here decides anything. The policy
// that uses it -- when to confirm, what to do when the mark will not land, what to print -- is in
// iotdata_node_firmware.h, which never learns that an esp32 answered.
//
// ------------------------------------------------------------------------------------------------------------------------
// WHAT ROLLBACK ACTUALLY IS, AND THE OBLIGATION IT CREATES
//
// With CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE the bootloader boots a newly-selected image in state
// PENDING_VERIFY and watches it. If that image reboots without having confirmed itself, the
// bootloader marks it ABORTED and boots the previous one instead. That is the whole safety net, and
// it is also a loaded gun: AN APP THAT NEVER CONFIRMS ITSELF ROLLS BACK ON EVERY OTA, for ever,
// and the symptom is an update that appears to work and is gone after the next restart.
//
// So that config option and iotdata_node_firmware_tick() are a matched pair. ENABLING THE FIRST
// WITHOUT CALLING THE SECOND IS STRICTLY WORSE THAN HAVING NEITHER -- and the second now lives a
// layer up, which is why this says so here, where the option is.
//
// A CABLE FLASH IS NOT ON PROBATION, and that is correct rather than a gap. esptool writes
// ota_data_initial.bin, which is 8 KB of 0xFF, so on the next boot the BOOTLOADER finds otadata in
// its initial state and writes the selection itself -- set_actual_ota_seq() in
// bootloader_utility.c, which commits ota_seq = slot + 1 and ota_state = ESP_OTA_IMG_VALID. So the
// running image reports `valid` from its first boot and is never pending. Probation exists to judge
// an image that arrived by itself; one that arrived on the end of a cable has already been judged by
// the person holding it. (Observed, not assumed: a freshly flashed C3 reads back
// otadata[0] seq=1 state=2.)
//
// WHICH IS ALSO WHY A PROBATION TEST NEEDS NO OTA. Writing an app into the other slot and committing
// an otadata entry with ota_state = ESP_OTA_IMG_NEW is precisely what esp_ota_set_boot_partition()
// does; the bootloader turns NEW into PENDING_VERIFY and boots it (bootloader_utility.c, under
// CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE). Both halves -- confirm, and roll back -- are then testable
// with one build and a cable.
//
// ANTI-ROLLBACK IS DELIBERATELY NOT ENABLED. CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK burns a secure
// version into eFuse, which is irreversible per device and would make a downgrade physically
// impossible -- including the deliberate downgrade to a known-good build that is the recovery path
// when a release turns out to be bad. The protection it offers is against an attacker replaying an
// old signed image, which is a threat this system does not yet have the signing to care about.
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#pragma GCC diagnostic pop

#include "d_firmware.h"

/* THE MARKER iotdata_node_firmware.h TESTS -- see d_firmware.h. */
#define D_FIRMWARE_PROVIDED 1

/* AND THE CAPABILITY THAT SAYS THERE ARE SLOTS TO REPORT. With this 1, "no slot" from the calls
   below means "I could not read it", which is a fault and gets said as one; with it 0 the same
   answer means "there is nothing here to read", which is not. */
#define D_FIRMWARE_SLOTTED  1

// ------------------------------------------------------------------------------------------------------------------------

/* The bootloader's enum, in this layer's terms. UNDEFINED is not a fault: it is what a
   cable-flashed factory image reads back, and it means nobody has an opinion. */
static inline d_firmware_state_t _d_firmware_state_of(const esp_ota_img_states_t st) {
    switch (st) {
    case ESP_OTA_IMG_NEW:
        return D_FIRMWARE_STATE_NEW;
    case ESP_OTA_IMG_PENDING_VERIFY:
        return D_FIRMWARE_STATE_PENDING;
    case ESP_OTA_IMG_VALID:
        return D_FIRMWARE_STATE_VALID;
    case ESP_OTA_IMG_INVALID:
        return D_FIRMWARE_STATE_INVALID;
    case ESP_OTA_IMG_ABORTED:
        return D_FIRMWARE_STATE_ABORTED;
    case ESP_OTA_IMG_UNDEFINED:
        break;
    default:
        break; /* -Wswitch-default: covered above, but the enum is the bootloader's, not ours */
    }
    return D_FIRMWARE_STATE_UNKNOWN;
}

// ------------------------------------------------------------------------------------------------------------------------

/* THE CHEAP QUERY. The running partition and its otadata entry, and nothing else -- no descriptor
   read of the other slot, because a periodic STATUS report asks this every time and wants none of
   that. Reports the slot it really booted from; the protocol's narrower field is not this layer's
   business. */
static inline bool firmware_slot(uint8_t *const out_slot, d_firmware_state_t *const out_state) {
    const esp_partition_t *const running = esp_ota_get_running_partition();
    if (running) {
        if (out_slot) {
            uint8_t slot = D_FIRMWARE_SLOT_UNKNOWN;
            if (running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY)
                slot = D_FIRMWARE_SLOT_FACTORY;
            else if (running->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN && running->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX)
                slot = (uint8_t)(running->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN);
            *out_slot = slot;
        }
        if (out_state) {
            esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
            *out_state = (esp_ota_get_state_partition(running, &st) == ESP_OK) ? _d_firmware_state_of(st) : D_FIRMWARE_STATE_UNKNOWN;
        }
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------------------

/* THE FULL QUERY: the above, plus where the slot is and what a rollback would land on. "Next update
   partition" is the one an OTA would be written to, which is by definition the one a rollback would
   come back from -- and the empty case is the honest answer on a fresh board, and the reason
   `reset firmware` refuses there. */
static inline bool firmware_image(d_firmware_image_t *const out) {
    if (!out) {
        *out = (d_firmware_image_t){ 0 };
        out->slot = D_FIRMWARE_SLOT_UNKNOWN;
        out->state = D_FIRMWARE_STATE_UNKNOWN;
        const esp_partition_t *const running = esp_ota_get_running_partition();
        if (running && firmware_slot(&out->slot, &out->state)) {
            out->address = (uint32_t)running->address;
            out->size_bytes = (uint32_t)running->size;
            (void)snprintf(out->label, sizeof(out->label), "%s", running->label);
            const esp_partition_t *const next = esp_ota_get_next_update_partition(NULL);
            if (next) {
                out->fallback_present = true;
                (void)snprintf(out->fallback_label, sizeof(out->fallback_label), "%s", next->label);
                /* 256 BYTES OF STACK, deliberately not held: esp_app_desc_t is read, two fields are copied
                out of it and it goes away with this block. A caller that wanted it cheaper would ask
                firmware_slot() instead, which is why that one exists. */
                esp_app_desc_t desc;
                if (esp_ota_get_partition_description(next, &desc) == ESP_OK) {
                    out->fallback_described = true;
                    (void)snprintf(out->fallback_project, sizeof(out->fallback_project), "%s", desc.project_name);
                    (void)snprintf(out->fallback_version, sizeof(out->fallback_version), "%s", desc.version);
                }
            }
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------------------

static inline bool firmware_confirm(void) {
    return esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
}

/* IS THERE ANYWHERE TO GO, asked separately so a caller can do its own tidying up BEFORE the point
   of no return. esp_ota_mark_app_invalid_rollback_and_reboot() does not return when it works, so
   anything that must be written down first has to be written down before it is called -- and
   writing it down before knowing the rollback is even possible would leave a refused command with
   side effects. */
static inline bool firmware_rollback_possible(void) {
    return esp_ota_check_rollback_is_possible();
}

/* Refuses on its own when there is nothing valid to go back to -- which is the case on a board that
   has only ever been cable-flashed -- so it cannot be used to reboot into a hole. DOES NOT RETURN
   when it succeeds. */
static inline bool firmware_rollback(void) {
    return esp_ota_mark_app_invalid_rollback_and_reboot() == ESP_OK;
}

// ------------------------------------------------------------------------------------------------------------------------

#endif /* D_FIRMWARE_ESP32_H */
