#ifndef D_FIRMWARE_H
#define D_FIRMWARE_H

// ------------------------------------------------------------------------------------------------------------------------
// d_firmware.h -- the SLOT an image runs from, what the bootloader thinks of it, and the two
// irreversible acts that end a probation one way or the other.
//
// Not content, and not the OTA blob format. d_module_otaslot.h writes the NEXT image; this one
// describes the image ALREADY RUNNING. They touch the same partitions and answer different
// questions, and they are separate because the second is needed on a board that will never take an
// OTA at all.
//
// ------------------------------------------------------------------------------------------------------------------------
// FACTS AND ACTS, NEVER POLICY
//
// This layer states what is true and does what it is told. "How long an image must run before we
// believe it", "retry a failed mark rather than give up", "what to call a slot in a log line" are
// all the same on every platform, so they live above this, in iotdata_node_firmware.h. What a slot
// IS -- whether there are any, which one is live, what the bootloader recorded about it, what a
// rollback would land on -- is knowable only per platform, so it lives here.
//
// ITS OWN VOCABULARY, DELIBERATELY. A d_ header may not look upward, so the state below is this
// layer's enum and NOT the protocol's IOTDATA_NODE_STATUS_IMAGE_STATE_*, which it would otherwise
// be tempting to number identically and pass straight through. iotdata_node_firmware.h translates
// with an explicit switch, so a renumber on either side breaks a build instead of quietly
// re-labelling an operator's image.
//
// ------------------------------------------------------------------------------------------------------------------------
// WHAT AN IMPLEMENTATION PROVIDES
//
//   #define D_FIRMWARE_PROVIDED 1            the marker iotdata_node_firmware.h tests. Not a
//                                            platform macro: that header is not allowed to know
//                                            what a platform is, so what it asks is "did somebody
//                                            answer", which is this.
//
//   bool firmware_slot(uint8_t *slot, d_firmware_state_t *state)
//                                            THE CHEAP QUERY: which slot is live and what the
//                                            bootloader recorded. Both outputs optional. False
//                                            means there is no slot to speak of, and is the honest
//                                            answer on an unslotted platform.
//
//   bool firmware_image(d_firmware_image_t *out)
//                                            THE FULL QUERY: the above, plus geometry and the
//                                            fallback. Costs a read of the other slot's descriptor,
//                                            which is why it is separate -- a boot banner wants all
//                                            of it once, and a periodic STATUS report wants none
//                                            of it ever.
//
//   bool firmware_confirm(void)              land the mark that ends probation. False means it did
//                                            not land, and the caller above will try again.
//
//   bool firmware_rollback_possible(void)    is there anywhere to go back to
//   bool firmware_rollback(void)             go there now. DOES NOT RETURN when it succeeds.
//
// A build that includes no implementation still compiles: iotdata_node_firmware.h answers "not a
// slotted platform" throughout -- which is also what a FORGOTTEN include looks like, so check this
// is in the list before believing it.
// ------------------------------------------------------------------------------------------------------------------------

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ------------------------------------------------------------------------------------------------------------------------

typedef enum {
    D_FIRMWARE_STATE_UNKNOWN = 0, /* no opinion: unslotted, cable-flashed, or unreadable          */
    D_FIRMWARE_STATE_VALID,       /* confirmed; this is the image to keep                        */
    D_FIRMWARE_STATE_PENDING,     /* booted and being judged -- ON PROBATION                     */
    D_FIRMWARE_STATE_NEW,         /* selected for a boot it has not had yet                      */
    D_FIRMWARE_STATE_INVALID,     /* marked bad; rolled back from                                */
    D_FIRMWARE_STATE_ABORTED,     /* probation ended without a verdict                           */
} d_firmware_state_t;

/* THE SLOT NUMBER IS THIS LAYER'S, NOT THE WIRE'S. A platform reports the slot it really booted
   from, however many it has; the protocol's four-bit field is a narrower thing and narrowing to it
   is the node layer's job. The two sentinels are outside any ordinary range on purpose. */
#define D_FIRMWARE_SLOT_FACTORY 0xFEu
#define D_FIRMWARE_SLOT_UNKNOWN 0xFFu

// ------------------------------------------------------------------------------------------------------------------------

typedef struct {
    uint8_t slot;             /* the live slot's ordinary number, or _FACTORY / _UNKNOWN         */
    d_firmware_state_t state; /* what the bootloader recorded about it                           */
    uint32_t address;         /* where it runs from                                              */
    uint32_t size_bytes;      /* how much room the slot has -- not how much the image uses       */
    char label[20];           /* the slot's own name, "" where the platform has none             */
    /* WHAT A ROLLBACK WOULD LAND ON. The part a caller cannot infer, and the part that says
       whether the safety net is actually strung. THREE CASES, KEPT APART rather than pre-worded,
       because the wording belongs above: no other slot at all, one that is empty, or one holding a
       readable image. A caller that renders "none" from the first and "(empty)" from the second is
       choosing words; this layer only reports which case it is. */
    bool fallback_present;
    bool fallback_described;
    char fallback_label[20];
    /* AS WIDE AS THE PLATFORM'S OWN FIELDS, not as wide as a log line wants. An esp32 keeps these
       in esp_app_desc_t as char[32] each, so narrowing them here would be this layer deciding how
       much of a version string an operator gets to see -- which is a display decision, and belongs
       with the rest of the wording above. Copying 32 into 20 is also exactly what
       -Wformat-truncation catches, and it caught it. */
    char fallback_project[32];
    char fallback_version[32];
} d_firmware_image_t;

// ------------------------------------------------------------------------------------------------------------------------

#endif /* D_FIRMWARE_H */
