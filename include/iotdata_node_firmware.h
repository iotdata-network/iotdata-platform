#ifndef IOTDATA_NODE_FIRMWARE_H
#define IOTDATA_NODE_FIRMWARE_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_firmware.h - the PROBATION an image serves, and what the protocol is told about it.
//
// Not content, and not the OTA blob format. iotdata_node_content_ota.h describes the bytes an update
// ARRIVES as; this describes the judging of the image that RESULTED. They meet only at the moment a
// blob is written, and keeping them apart is what lets this file exist before any of the content
// work does.
//
// AND NOT THE SLOT ITSELF. "Which partition am I running from, what did the bootloader record about
// it, and is there anywhere to fall back to" are answerable only per platform, so they live in
// device/d_firmware_<platform>.h and this header never learns which one answered. What is left here
// is the part that is the same everywhere: a clock, a retry, and the translation into the wire's
// own vocabulary.
//
// THE APPLICATION NAMES THE PROVIDER. Nothing here includes a d_ header -- an app's include list is
// the honest manifest of what is in its build, and a node header that reached down and pulled one
// in would make that list a lie. A build that names no provider still compiles, and answers "not a
// slotted platform" throughout: WHICH IS ALSO WHAT A FORGOTTEN INCLUDE LOOKS LIKE, so check the
// app's list before believing it.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// WHY CONFIRMATION IS A TICK AND NOT THE END OF INITIALISATION
//
// "The hardware came up" is necessary and not sufficient. An image that initialises its radio and
// then dies in its first minute -- a wedged main loop, a watchdog reset, a null dereference on the
// first frame that arrives -- is EXACTLY the image rollback exists to undo, and confirming at the
// end of init would confirm it before it had a chance to fail.
//
// So the evidence is time spent in the loop: begin() is called once the application considers itself
// up, and tick() confirms only after IOTDATA_NODE_FIRMWARE_VALIDATE_S of the loop actually running.
// Anything that kills the node inside that window -- panic, task watchdog, brownout -- takes the
// rollback with it, because none of them reach the confirmation.
//
// A FAILED CONFIRMATION IS RETRIED rather than given up on, because the consequence of not landing
// it is losing a good image at the next restart. The retry is simply another full validate period,
// which keeps a persistently failing NVS from filling the log.
//
// THE VALIDATE PERIOD IS A BUILD OPTION, not a CONFIG row. It is needed before CONFIG is loaded (and
// before CONFIG exists at all on a node that has none), it is an engineering judgement about how long
// a fault takes to show rather than a site preference, and a row an operator could set to zero would
// quietly disarm the only protection an unattended node has.
//
// AND THE OBLIGATION RUNS THE OTHER WAY TOO: a platform that enables bootloader rollback and never
// reaches tick() rolls back on every OTA, for ever. See WHAT ROLLBACK ACTUALLY IS in
// device/d_firmware_esp32.h, where that option is turned on.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <assert.h>

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_FIRMWARE_VALIDATE_S
#define IOTDATA_NODE_FIRMWARE_VALIDATE_S 60u /* of the main loop running, not of being powered */
#endif

#ifndef IOTDATA_NODE_FIRMWARE_STR_MAX
#define IOTDATA_NODE_FIRMWARE_STR_MAX 160
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

typedef enum {
    IOTDATA_NODE_FIRMWARE_EVENT_NONE = 0,       /* nothing to do, or not yet due                      */
    IOTDATA_NODE_FIRMWARE_EVENT_CONFIRMED,      /* probation passed and the image is now VALID         */
    IOTDATA_NODE_FIRMWARE_EVENT_CONFIRM_FAILED, /* the mark did not land -- will be retried            */
} iotdata_node_firmware_event_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SEAM. Four private shims, and the only part of this file that varies: everything below them is
// written once. A provider absent is not an error -- see THE APPLICATION NAMES THE PROVIDER above.

#if defined(D_FIRMWARE_PROVIDED)

#if !defined(D_FIRMWARE_SLOTTED)
#error "a d_firmware provider must say whether the platform has slots: see device/d_firmware.h"
#endif

static inline bool _iotdata_node_firmware_pending(void) {
    d_firmware_state_t state = D_FIRMWARE_STATE_UNKNOWN;
    return firmware_slot(NULL, &state) && state == D_FIRMWARE_STATE_PENDING;
}
static inline bool _iotdata_node_firmware_confirm(void) {
    return firmware_confirm();
}
static inline bool _iotdata_node_firmware_can_rollback(void) {
    return firmware_rollback_possible();
}
static inline bool _iotdata_node_firmware_do_rollback(void) {
    return firmware_rollback();
}

#else /* no provider: every answer is "there is no slot here", which is a real answer */

#define D_FIRMWARE_SLOTTED 0

static inline bool _iotdata_node_firmware_pending(void) {
    return false;
}
static inline bool _iotdata_node_firmware_confirm(void) {
    return false;
}
static inline bool _iotdata_node_firmware_can_rollback(void) {
    return false;
}
static inline bool _iotdata_node_firmware_do_rollback(void) {
    return false;
}

#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE PROBATION CLOCK. Platform-free, and the whole reason this file still exists.
//
// SINGLE TRANSLATION UNIT: these two are file-static, so begin() and tick() must be called from the
// same .c. Every application includes this through iotdata_node_platform.h in exactly one place,
// which is why that holds -- but it is a property of the build and not of the code, so it is said
// out loud here rather than left to be discovered.

static uint32_t _iotdata_node_firmware_began_ms = 0u;
static bool _iotdata_node_firmware_probation = false; /* PENDING, and not yet confirmed by us */

/* Whether this boot is being judged. False after a cable flash, and false once confirmed. */
static inline bool iotdata_node_firmware_on_probation(void) {
    return _iotdata_node_firmware_probation;
}

/* Call once the application considers itself up -- after the hardware it cannot work without has
   started. Reads the state rather than assuming it, and re-reads it on every call: a cable flash has
   none, an OTA has PENDING, and a slot that has already been confirmed has VALID. */
static inline void iotdata_node_firmware_begin(const uint32_t now_ms) {
    _iotdata_node_firmware_began_ms = now_ms;
    _iotdata_node_firmware_probation = _iotdata_node_firmware_pending();
}

/* Every loop pass. Does nothing at all unless this boot is on probation.
   THE SUBTRACTION IS DELIBERATELY UNSIGNED and done before the comparison, so a now_ms that has
   wrapped past 2^32 still measures the elapsed period correctly. */
static inline iotdata_node_firmware_event_t iotdata_node_firmware_tick(const uint32_t now_ms) {
    if (!_iotdata_node_firmware_probation)
        return IOTDATA_NODE_FIRMWARE_EVENT_NONE;
    if ((uint32_t)(now_ms - _iotdata_node_firmware_began_ms) < (uint32_t)IOTDATA_NODE_FIRMWARE_VALIDATE_S * 1000u)
        return IOTDATA_NODE_FIRMWARE_EVENT_NONE;
    if (_iotdata_node_firmware_confirm()) {
        _iotdata_node_firmware_probation = false;
        return IOTDATA_NODE_FIRMWARE_EVENT_CONFIRMED;
    }
    /* Stay on probation and come back in another full period: losing a good image at the next
       restart is worse than trying again, and a fresh period keeps a failing store out of the log. */
    _iotdata_node_firmware_began_ms = now_ms;
    return IOTDATA_NODE_FIRMWARE_EVENT_CONFIRM_FAILED;
}

/* Give up on the running image and return to the previous one, now. ASKED IN TWO PARTS so a caller
   can do its own tidying up BEFORE the point of no return -- the second does not return when it
   succeeds, so anything that must be written down has to be written down first, and writing it down
   before knowing the rollback is even possible would leave a refused command with side effects. */
static inline bool iotdata_node_firmware_rollback_possible(void) {
    return _iotdata_node_firmware_can_rollback();
}

static inline bool iotdata_node_firmware_rollback(void) {
    return _iotdata_node_firmware_do_rollback();
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE WIRE'S VOCABULARY. The device layer answers in its own terms and this maps them, once.

#if D_FIRMWARE_SLOTTED

/* AN EXPLICIT SWITCH AND NOT A CAST, although the two enumerations could have been numbered to make
   one work: a renumber on either side would then silently re-label an operator's image, and a
   missing case here is a build error instead. */
static inline uint8_t _iotdata_node_firmware_state_wire(const d_firmware_state_t state) {
    switch (state) {
    case D_FIRMWARE_STATE_VALID:
        return IOTDATA_NODE_STATUS_IMAGE_STATE_VALID;
    case D_FIRMWARE_STATE_PENDING:
        return IOTDATA_NODE_STATUS_IMAGE_STATE_PENDING;
    case D_FIRMWARE_STATE_NEW:
        return IOTDATA_NODE_STATUS_IMAGE_STATE_NEW;
    case D_FIRMWARE_STATE_INVALID:
        return IOTDATA_NODE_STATUS_IMAGE_STATE_INVALID;
    case D_FIRMWARE_STATE_ABORTED:
        return IOTDATA_NODE_STATUS_IMAGE_STATE_ABORTED;
    case D_FIRMWARE_STATE_UNKNOWN:
        break;
    default:
        break; /* -Wswitch-default: covered above, and a wider device enum must not pack as a state */
    }
    return IOTDATA_NODE_STATUS_IMAGE_STATE_UNKNOWN;
}

/* THE SLOT FIELD IS FOUR BITS WIDE and two of its sixteen values are taken by FACTORY and UNKNOWN,
   so only slots 0..13 can be said at all. THE CLAMP BELONGS HERE rather than in the platform: it is
   the protocol that is narrow, not the hardware, and a platform that booted slot 14 should report
   14 and be told it cannot be expressed -- not quietly report something else. */
static inline uint8_t _iotdata_node_firmware_slot_wire(const uint8_t slot) {
    if (slot == D_FIRMWARE_SLOT_FACTORY)
        return IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY;
    if (slot < IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY)
        return slot;
    return IOTDATA_NODE_STATUS_IMAGE_SLOT_UNKNOWN;
}

static inline bool iotdata_node_firmware_image_status(uint8_t *const out) {
    uint8_t slot = D_FIRMWARE_SLOT_UNKNOWN;
    d_firmware_state_t state = D_FIRMWARE_STATE_UNKNOWN;
    if (out && firmware_slot(&slot, &state)) {
        *out = IOTDATA_NODE_STATUS_IMAGE_PACK(_iotdata_node_firmware_slot_wire(slot), _iotdata_node_firmware_state_wire(state));
        return true;
    }
    return false;
}

#else

static inline bool iotdata_node_firmware_image_status(__attribute__((unused)) uint8_t *const out) {
    return false;
}

#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE WORDING. One line for the boot banner and for an operator: where we are running from, what the
// bootloader thinks of it, and WHAT WE WOULD FALL BACK TO -- which is the part that cannot be
// inferred, and the part that says whether the safety net is actually strung.
//
// PROBATION IS READ FROM THE STATE, not from our own flag, so this is printable BEFORE begin() has
// run -- which is where a boot banner wants it. It also reports what the bootloader decided rather
// than what we noticed, and it clears by itself once the mark lands and the state turns VALID.
//
// AND THE WORDS ARE CHOSEN HERE, not below the seam, because four applications would otherwise each
// invent their own. The device layer reports which of the three fallback cases it found; naming them
// "none" and "(empty)" is this layer's business.

#if D_FIRMWARE_SLOTTED

static inline const char *iotdata_node_firmware_str(char *const buf, const size_t size) {
    if (buf && size > 0) {
        d_firmware_image_t img;
        if (!firmware_image(&img))
            return snprintf_inline(buf, size, "slot=unknown");
        /* 64 BYTES: the widest is 54 -- a 19-character label, " (", 16 of the project, a space, 14 of
        the version, ")" and the terminator. THE TRUNCATION TO 16 AND 14 IS DELIBERATE and is this
        layer's call: the device reports the platform's full fields and a banner line gets as much of
        them as a banner line can afford. */
        char other[64];
        if (!img.fallback_present)
            (void)snprintf(other, sizeof(other), "none");
        else if (!img.fallback_described)
            (void)snprintf(other, sizeof(other), "%s (empty)", img.fallback_label);
        else
            (void)snprintf(other, sizeof(other), "%s (%.16s %.14s)", img.fallback_label, img.fallback_project, img.fallback_version);
        const uint8_t state = _iotdata_node_firmware_state_wire(img.state);
        return snprintf_inline(buf, size, "slot=%s at 0x%06" PRIx32 " %" PRIu32 "K state=%s%s, fallback=%s", img.label[0] != '\0' ? img.label : "?", img.address, img.size_bytes / 1024u,
                               img.state == D_FIRMWARE_STATE_UNKNOWN ? "none" : iotdata_node_tlv_status_image_state_str(state), img.state == D_FIRMWARE_STATE_PENDING ? " ON PROBATION" : "", other);
    }
    return "";
}

#else

static inline const char *iotdata_node_firmware_str(char *const buf, const size_t size) {
    if (buf && size > 0)
        return snprintf_inline(buf, size, "slot=n/a (not a slotted platform)");
    return "";
}

#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_FIRMWARE_H */
