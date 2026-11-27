#ifndef D_FIRMWARE_LINUX_H
#define D_FIRMWARE_LINUX_H

// ------------------------------------------------------------------------------------------------------------------------
// d_firmware_linux.h -- the running slot on a host, which is to say: there isn't one.
//
// A host runs the binary it was told to run, from a filesystem, with no bootloader watching it and
// nothing to fall back to. So every answer here is "no", and that is a FACT about the platform
// rather than a gap in the port -- which is exactly why this file exists instead of the include
// being left out. An absent include and a platform with nothing to say look identical from above,
// and only one of them is correct; naming this in the app's include list is what tells them apart.
//
// AND IT IS WHERE THE A/B WORK LANDS. The ROCK images already have the harder half of this --
// read-only overlay, A/B/factory slots selected by disk metadata, a selector in the loader gap --
// and when that grows a "confirm this boot or fall back" contract, it is this file that gains it
// and D_FIRMWARE_SLOTTED that turns 1. Everything above this header is already written for it.
// ------------------------------------------------------------------------------------------------------------------------

#include "d_firmware.h"

/* THE MARKER iotdata_node_firmware.h TESTS -- see d_firmware.h. Somebody DID answer; the answer is
   that this platform has no slots. */
#define D_FIRMWARE_PROVIDED 1

/* AND THE CAPABILITY THAT SAYS WHICH KIND OF "NO" THIS IS. "This platform has no slots" and "this
   platform has slots and I could not read them" are different facts and want different words from
   an operator's point of view, and only the platform knows which it is. */
#define D_FIRMWARE_SLOTTED  0

// ------------------------------------------------------------------------------------------------------------------------

static inline bool firmware_slot(__attribute__((unused)) uint8_t *const out_slot, __attribute__((unused)) d_firmware_state_t *const out_state) {
    return false;
}

static inline bool firmware_image(__attribute__((unused)) d_firmware_image_t *const out) {
    return false;
}

/* Nothing is ever on probation here, so nothing ever asks -- but an honest "no" costs nothing and
   is better than an inviting "yes" if something ever does. */
static inline bool firmware_confirm(void) {
    return false;
}

static inline bool firmware_rollback_possible(void) {
    return false;
}

static inline bool firmware_rollback(void) {
    return false;
}

// ------------------------------------------------------------------------------------------------------------------------

#endif /* D_FIRMWARE_LINUX_H */
