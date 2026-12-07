#ifndef IOTDATA_NODE_CONFIG_CART_H
#define IOTDATA_NODE_CONFIG_CART_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_config_cart.h - CONFIG rows for the switched-rail companion (d_interface_cart.h).
//
// A SUBSYSTEM, like the radio's block and the mesh's: a node either tows a cart or it does not, and
// that says nothing about what else it is. The relay is the first to carry one; nothing here is
// relay-shaped.
//
// OFF BY DEFAULT, which is the important row. Every node that compiles this block gets the rows, and
// almost none of them have a cart wired -- a node that switched an unconnected pin on a schedule
// would be harmless, and a node that switched a pin someone had used for something ELSE would not
// be. So the default is a table that does nothing until somebody says otherwise, and CART_ENABLE
// carries REBOOT because the module is brought up once at start.
//
// WHY THESE ARE SETTINGS AND NOT CONSTANTS. A window is expensive -- it is the only thing on the
// site that draws real current -- and how often it is worth paying for depends on where the node is
// and what season it is. Being able to slow a site down to daily from the far end of a radio link,
// or open one on demand when somebody is about to drive out to it, is most of the value.
//
// WHAT IS NOT HERE: the PINS. Which GPIO switches the rail is a fact about the board, not a decision
// about the deployment; getting it wrong does not need a tuning knob, it needs a different build.
// They are compile-time overrides on the module, like the radio's module type.
//
//     #include "iotdata_node_config.h"            // the types
//     #include "iotdata_node_config_cart.h"       // this block
//     #define IOTDATA_NODE_CONFIG_ENTRIES(X)
//         X(...this app's own...)
//         IOTDATA_NODE_CONFIG_ENTRIES_CART(X)
//     #include "iotdata_node_config.h"            // expand
//     #include "iotdata_node_config_cart.h"       // and now iotdata_node_config_cart_apply()
//
// 0x58-0x5F, and never reused. (Said 0x0D0-0x0DF until 2026-12-07 and never did: the eight
// IOTDATA_NODE_CFGID_CART_* below are 0x58..0x5F, which is what a manager has always had to address.)
//
// UNITS ARE IN THE NAME, and they differ on purpose: the two schedule numbers are MINUTES because
// nobody reasons about a maintenance interval in seconds, and the three window numbers are SECONDS
// because they are the length of a boot and a shutdown. Converting silently at the seam would be one
// more place to be wrong.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_CART_ENABLE
#define IOTDATA_NODE_CONFIG_CART_ENABLE false
#endif
#ifndef IOTDATA_NODE_CONFIG_CART_INTERVAL_MIN
#define IOTDATA_NODE_CONFIG_CART_INTERVAL_MIN (12u * 60u) /* twice a day */
#endif
#ifndef IOTDATA_NODE_CONFIG_CART_BOOT_S
#define IOTDATA_NODE_CONFIG_CART_BOOT_S 120u
#endif
#ifndef IOTDATA_NODE_CONFIG_CART_SILENT_S
#define IOTDATA_NODE_CONFIG_CART_SILENT_S 15u
#endif
#ifndef IOTDATA_NODE_CONFIG_CART_SETTLE_S
#define IOTDATA_NODE_CONFIG_CART_SETTLE_S 30u
#endif
#ifndef IOTDATA_NODE_CONFIG_CART_LIMIT_MIN
#define IOTDATA_NODE_CONFIG_CART_LIMIT_MIN 120u
#endif
#ifndef IOTDATA_NODE_CONFIG_CART_RETRY_MIN
#define IOTDATA_NODE_CONFIG_CART_RETRY_MIN (12u * 60u)
#endif
#ifndef IOTDATA_NODE_CONFIG_CART_RETRY_MAX
#define IOTDATA_NODE_CONFIG_CART_RETRY_MAX 4u
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

static bool iotdata_node_config_cart_boot_ok(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u);
static bool iotdata_node_config_cart_limit_ok(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u);

#ifndef IOTDATA_NODE_CONFIG_CART_NOTIFY
static inline bool iotdata_node_config_cart_changed(__attribute__((unused)) const iotdata_node_config_row_t *const row, __attribute__((unused)) const iotdata_node_config_value_t *const was,
                                                    __attribute__((unused)) const iotdata_node_config_info_t *const info) {
    return false;
}
#define IOTDATA_NODE_CONFIG_CART_NOTIFY iotdata_node_config_cart_changed
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CFGID_CART_ENABLE       0x58
#define IOTDATA_NODE_CFGID_CART_INTERVAL_MIN 0x59
#define IOTDATA_NODE_CFGID_CART_BOOT_S       0x5A
#define IOTDATA_NODE_CFGID_CART_SILENT_S     0x5B
#define IOTDATA_NODE_CFGID_CART_SETTLE_S     0x5C
#define IOTDATA_NODE_CFGID_CART_LIMIT_MIN    0x5D
#define IOTDATA_NODE_CFGID_CART_RETRY_MIN    0x5E
#define IOTDATA_NODE_CFGID_CART_RETRY_MAX    0x5F

// -----------------------------------------------------------------------------------------------------------------------------------------

/* CART_ENABLE IS FLAG_REBOOT SINCE 2026-12-07 (I.27), to agree with DDUP_ENABLE -- the same kind of
   row in the sibling block, which had the considered choice. A subsystem whose init runs ONCE at
   startup cannot be brought up half-configured by a row written mid-flight, and `cart_init()` takes
   the pin and the whole config and is never called again. It is also the sharp end of the notify
   gap: an operator turning the cart off over the air used to get a `conf` reply saying it was off
   while the rail still came up on schedule. A reboot makes that disagreement impossible rather than
   merely unlikely, which is the right trade for a row nobody writes in normal running.

   THE OTHER SEVEN ROWS STILL HAVE THAT GAP, and it is not the relay's to close alone:
   IOTDATA_NODE_CONFIG_CART_NOTIFY defaults to a `return false` stub and no application overrides
   it -- and neither does any application override DDUP's, so `DDUP_PORT`, `DDUP_PEERS`,
   `DDUP_DELAY_MS` and `DDUP_HOLD_MS` sit in exactly the same position. Writing one of these rows is
   accepted, persisted and reported, and the running subsystem is never told. ddup is therefore the
   right precedent for the ENABLE row above and NOT a counter-example for the rest; whatever answers
   it answers both blocks at once. Open, as the back half of I.27. */
#define IOTDATA_NODE_CONFIG_ENTRIES_CART(X) \
    X(CART_ENABLE, IOTDATA_NODE_CFGID_CART_ENABLE, BOOL, 0, 1, IOTDATA_NODE_CONFIG_CART_ENABLE, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_CART_NOTIFY, "enabled") \
    X(CART_INTERVAL_MIN, IOTDATA_NODE_CFGID_CART_INTERVAL_MIN, U16, 0, 10080, IOTDATA_NODE_CONFIG_CART_INTERVAL_MIN, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CART_NOTIFY, \
      "period between windows, measured from the last cut") \
    X(CART_BOOT_S, IOTDATA_NODE_CFGID_CART_BOOT_S, U16, 5, 3600, IOTDATA_NODE_CONFIG_CART_BOOT_S, IOTDATA_NODE_CONFIG_FLAG_NONE, iotdata_node_config_cart_boot_ok, IOTDATA_NODE_CONFIG_CART_NOTIFY, \
      "time to hear the first cartbeat before giving up on the boot") \
    X(CART_SILENT_S, IOTDATA_NODE_CFGID_CART_SILENT_S, U16, 1, 3600, IOTDATA_NODE_CONFIG_CART_SILENT_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CART_NOTIFY, "time without a cartbeat before believing it has stopped") \
    X(CART_SETTLE_S, IOTDATA_NODE_CFGID_CART_SETTLE_S, U16, 0, 3600, IOTDATA_NODE_CONFIG_CART_SETTLE_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CART_NOTIFY, "time the shutdown gets after that, before the rail goes down") \
    X(CART_LIMIT_MIN, IOTDATA_NODE_CFGID_CART_LIMIT_MIN, U16, 1, 1440, IOTDATA_NODE_CONFIG_CART_LIMIT_MIN, IOTDATA_NODE_CONFIG_FLAG_NONE, iotdata_node_config_cart_limit_ok, IOTDATA_NODE_CONFIG_CART_NOTIFY, \
      "time until a still-beating cart is cut anyway, safety backstop") \
    X(CART_RETRY_MIN, IOTDATA_NODE_CFGID_CART_RETRY_MIN, U16, 0, 10080, IOTDATA_NODE_CONFIG_CART_RETRY_MIN, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CART_NOTIFY, "time added to the interval per consecutive failed window") \
    X(CART_RETRY_MAX, IOTDATA_NODE_CFGID_CART_RETRY_MAX, U8, 0, 60, IOTDATA_NODE_CONFIG_CART_RETRY_MAX, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CART_NOTIFY, "failures that back-off keeps stretching for")

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_CART_H */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#if defined(IOTDATA_NODE_CONFIG_EXPANDED) && !defined(IOTDATA_NODE_CONFIG_CART_APPLIED)
#define IOTDATA_NODE_CONFIG_CART_APPLIED

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static bool iotdata_node_config_cart_boot_ok(__attribute__((unused)) const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v, const struct iotdata_node_config_update *const u) {
    iotdata_node_config_value_t limit;
    return iotdata_node_config_update_peek(u, IOTDATA_NODE_CFGID_CART_LIMIT_MIN, &limit) && v->u < limit.u * 60u;
}
static bool iotdata_node_config_cart_limit_ok(__attribute__((unused)) const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v, const struct iotdata_node_config_update *const u) {
    iotdata_node_config_value_t boot;
    return iotdata_node_config_update_peek(u, IOTDATA_NODE_CFGID_CART_BOOT_S, &boot) && v->u * 60u > boot.u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_NO_APPLY

static inline void iotdata_node_config_cart_apply(cart_config_t *const c, const gpio_num_t pin_power, const gpio_num_t pin_live) {
    if (c) {
        c->pin_power = pin_power;
        c->pin_live = pin_live;
        c->interval_ms = (uint32_t)iotdata_node_config_u16(CART_INTERVAL_MIN) * 60u * 1000u;
        c->boot_ms = (uint32_t)iotdata_node_config_u16(CART_BOOT_S) * 1000u;
        c->silent_ms = (uint32_t)iotdata_node_config_u16(CART_SILENT_S) * 1000u;
        c->settle_ms = (uint32_t)iotdata_node_config_u16(CART_SETTLE_S) * 1000u;
        c->limit_ms = (uint32_t)iotdata_node_config_u16(CART_LIMIT_MIN) * 60u * 1000u;
        c->retry_ms = (uint32_t)iotdata_node_config_u16(CART_RETRY_MIN) * 60u * 1000u;
        c->retry_max = iotdata_node_config_u8(CART_RETRY_MAX);
    }
}

#endif /* !IOTDATA_NODE_CONFIG_NO_APPLY */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_EXPANDED && !IOTDATA_NODE_CONFIG_CART_APPLIED */
