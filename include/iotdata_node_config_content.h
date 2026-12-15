#ifndef IOTDATA_NODE_CONFIG_CONTENT_H
#define IOTDATA_NODE_CONFIG_CONTENT_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_config_content.h - CONFIG rows for the content store.
//
// TWO GROUPS, SPLIT BY BACKEND, which is the cut iotdata_node_config_bbox.h makes and for the same
// reason:
//
//     IOTDATA_NODE_CONFIG_ENTRIES_CONTENT(X)        what EVERY content store has
//     IOTDATA_NODE_CONFIG_ENTRIES_CONTENT_OTA(X)    and a node that can APPLY a firmware bundle
//     IOTDATA_NODE_CONFIG_ENTRIES_CONTENT_FILE(X)   what only a DIRECTORY-backed one has
//
// The general group is one row, and one row is the honest size of it: whether this node keeps
// content at all. Everything else about a device's store is decided by the partition table -- where
// it is, and how big it is allowed to get -- and a row that restated either would be a row that can
// disagree with the flash layout.
//
// The file group is the part that only means something on a filesystem: which directory, and a
// BUDGET. A device's store is bounded by its partition and the worst a runaway insert can do is
// fill the megabyte set aside for it; a directory on a gateway's root filesystem has no such edge,
// and content is the one thing here that arrives from elsewhere in arbitrary quantity. See
// d_module_filestore_linux.h, which does the arithmetic.
//
//     #include "iotdata_node_config.h"                 // the types
//     #include "iotdata_node_config_content.h"         // the row blocks
//     #define IOTDATA_NODE_CONFIG_ENTRIES(X)
//         X(...this app's own...)
//         IOTDATA_NODE_CONFIG_ENTRIES_CONTENT(X)
//         IOTDATA_NODE_CONFIG_ENTRIES_CONTENT_FILE(X)
//     #include "iotdata_node_config.h"                 // expand
//
// 0x0F0 general, 0x110 file, and never reused.
//
// 0x100 IS SKIPPED, which is not tidiness but a collision. The shared blocks have been marching up
// in sixteens since 0x020, and an application's OWN rows live in the same flat space -- the gateway
// took 0x101 for LORA_PORT long before the shared blocks reached there. A shared id is in config
// files on actual machines, so it cannot be moved later and must not be handed out twice; the
// sixteen that is already occupied is the one that gets left alone.
//
// WHY ENABLED IS A ROW AND NOT A BUILD FLAG. A node that is misbehaving is a node you cannot
// reflash, and content is the mechanism by which you would otherwise fix it -- so the ability to
// stop it accepting any more, on the node that is actually filling its flash, is worth a row. It is
// also the row that makes a FLEET decision possible: a relay at a remote site can be told to stop
// taking bundles without being told anything else, and without a visit.
//
// IT IS A GATE ON ACCEPTING, NOT ON HOLDING. Turning it off does not delete what is already there
// and does not stop a consumer finishing with what it owns: a store that threw away a firmware
// bundle because somebody narrowed a setting would be a store nobody could trust with one. What it
// stops is the next insert.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_CONTENT_ENABLED
#define IOTDATA_NODE_CONFIG_CONTENT_ENABLED true /* a node built with a store is a node meant to use it */
#endif
#ifndef IOTDATA_NODE_CONFIG_CONTENT_OTA_ENABLED
#define IOTDATA_NODE_CONFIG_CONTENT_OTA_ENABLED true /* a node built with the consumer is meant to take one */
#endif

/* THE OFFERS DEFAULTS, AND THEY ARE WRITTEN OUT HERE RATHER THAN NAMED FROM THE MODULE.
 *
 * The first version of these rows referenced IOTDATA_NODE_CONTENT_OFFERS_* and
 * IOTDATA_NODE_CONTENT_MANIFESTS_MAX directly, which is the obvious way to keep one number in one
 * place -- and it broke the gateway's unit build, because THIS HEADER IS A ROW-DEFINITION HEADER
 * WITH NO INCLUDES. The rows are expanded by the application at a point of its own choosing, and
 * the gateway expands them BEFORE it includes the content module (which has a three-header REQUIRES
 * chain of its own and cannot be pulled in from here). A macro that resolves only in the apps that
 * happen to include things in the other order is a latent break in every future one.
 *
 * SO THE NUMBERS ARE LITERALS, AND THE AGREEMENT IS ASSERTED. The bottom of
 * iotdata_node_content_manifest.h -- the one place that can see both sets -- carries a
 * _Static_assert per value, guarded on this header having been included. The reasoning for each
 * number lives there, with the constant it is a copy of; what is here is the copy and the way it is
 * kept honest. */
#ifndef IOTDATA_NODE_CONFIG_CONTENT_OFFERS_LIMIT
#define IOTDATA_NODE_CONFIG_CONTENT_OFFERS_LIMIT 8 /* == IOTDATA_NODE_CONTENT_MANIFESTS_MAX */
#endif
#ifndef IOTDATA_NODE_CONFIG_CONTENT_OFFERS_MAX
#define IOTDATA_NODE_CONFIG_CONTENT_OFFERS_MAX IOTDATA_NODE_CONFIG_CONTENT_OFFERS_LIMIT
#endif
#ifndef IOTDATA_NODE_CONFIG_CONTENT_OFFERS_ORIGIN_PCT
#define IOTDATA_NODE_CONFIG_CONTENT_OFFERS_ORIGIN_PCT 75 /* == IOTDATA_NODE_CONTENT_OFFERS_ORIGIN_PCT */
#endif
#ifndef IOTDATA_NODE_CONFIG_CONTENT_OFFERS_EXPIRE_M
#define IOTDATA_NODE_CONFIG_CONTENT_OFFERS_EXPIRE_M 0 /* off; == IOTDATA_NODE_CONTENT_OFFERS_EXPIRE_M */
#endif
/* 0x31 == OLDEST (0x1) | PROTECT_CLAIMED (0x10) | PROTECT_HELD (0x20). Written as the number
   because the three names it is made of are in the module this header cannot include. */
#ifndef IOTDATA_NODE_CONFIG_CONTENT_OFFERS_FULL
#define IOTDATA_NODE_CONFIG_CONTENT_OFFERS_FULL 0x31
#endif

/* 0 == KEEP_ALL: hold every packing of a file and choose at fetch, which is what this module did
   before the rule existed and what a RELAY must go on doing. The number rather than the name, for
   the reason above. */
#ifndef IOTDATA_NODE_CONFIG_CONTENT_OFFERS_DUP
#define IOTDATA_NODE_CONFIG_CONTENT_OFFERS_DUP 0
#endif

/* THE TRANSFER TIMINGS. Copies of iotdata_node_content_transfer.h's constants, asserted against
   them in the one place that sees both -- the same arrangement, and the same reason, as the offers
   defaults above. The relationship BETWEEN them is what matters and is enforced twice: a
   _Static_assert for the build, and a clamp at the policy seam for whatever an operator types. */
#ifndef IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_REASK_S
#define IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_REASK_S 25 /* == IOTDATA_NODE_CONTENT_TRANSFER_REASK_S */
#endif
#ifndef IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_ROUNDTRIP_S
#define IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_ROUNDTRIP_S 20 /* == IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S */
#endif
#ifndef IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_STALL_S
#define IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_STALL_S 90 /* == IOTDATA_NODE_CONTENT_TRANSFER_STALL_S */
#endif

#ifndef IOTDATA_NODE_CONFIG_CONTENT_FILE_DIRECTORY
#define IOTDATA_NODE_CONFIG_CONTENT_FILE_DIRECTORY "."
#endif

#ifndef IOTDATA_NODE_CONFIG_CONTENT_FILE_MAX_BYTES
#define IOTDATA_NODE_CONFIG_CONTENT_FILE_MAX_BYTES 0u /* 0 = whatever the filesystem has, which is right only on its own volume */
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_CONTENT_FILE_DIRECTORY_MAX
#define IOTDATA_NODE_CONFIG_CONTENT_FILE_DIRECTORY_MAX 127
#endif

#ifndef IOTDATA_NODE_CONFIG_CONTENT_NOTIFY
static inline bool iotdata_node_config_content_changed(__attribute__((unused)) const iotdata_node_config_row_t *const row, __attribute__((unused)) const iotdata_node_config_value_t *const was,
                                                       __attribute__((unused)) const iotdata_node_config_info_t *const info) {
    return false;
}
#define IOTDATA_NODE_CONFIG_CONTENT_NOTIFY iotdata_node_config_content_changed
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CFGID_CONTENT_ENABLED              0x68
#define IOTDATA_NODE_CFGID_CONTENT_OTA_ENABLED          0x69
#define IOTDATA_NODE_CFGID_CONTENT_FILE_DIRECTORY       0x6A
#define IOTDATA_NODE_CFGID_CONTENT_FILE_MAX_BYTES       0x6B
/* THE OFFERS POLICY, and it fills content's block exactly: 0x68-0x6F is eight ids and these are the
   last four of them. */
#define IOTDATA_NODE_CFGID_CONTENT_OFFERS_MAX           0x6C
#define IOTDATA_NODE_CFGID_CONTENT_OFFERS_ORIGIN_PCT    0x6D
#define IOTDATA_NODE_CFGID_CONTENT_OFFERS_EXPIRE_M      0x6E
#define IOTDATA_NODE_CFGID_CONTENT_OFFERS_FULL          0x6F
/* AND CONTENT SPILLS INTO A SECOND BLOCK AT 0x70, which is the next free sixteen -- the shared
   blocks have been marching up in sixteens since 0x020 and nothing had reached 0x70 yet. It is
   deliberately not squeezed into BATT's spare three (0x65-0x67): a row in another subject's block
   is a row nobody will find, and the blocks are the only index this space has.
 *
 * IT IS ALSO KNOWN TO BE TEMPORARY. These ids are being refactored into SETTINGS with a recursive
 * KVR, which re-keys the whole space; until then a subject that outgrows its sixteen takes the next
 * free one rather than holding up the work that needed the row. (Matt, 2026-12-11.) */
#define IOTDATA_NODE_CFGID_CONTENT_OFFERS_DUP           0x70
/* AND THE TRANSFER HALF TAKES THE NEXT THREE. Content's second block (0x70) now carries the offers
   duplicate rule and the transfer timings together, which is a sixteen shared by two subjects -- it
   is the honest grouping until the SETTINGS/KVR refactor re-keys the space, and holding the work up
   for a tidier geometry would be the wrong trade (Matt, 2026-12-11). */
#define IOTDATA_NODE_CFGID_CONTENT_TRANSFER_REASK_S     0x71
#define IOTDATA_NODE_CFGID_CONTENT_TRANSFER_ROUNDTRIP_S 0x72
#define IOTDATA_NODE_CFGID_CONTENT_TRANSFER_STALL_S     0x73

/* 0x0F0-0x0FF -- every content store, whatever backend it writes to
 *
 * THE OFFERS ROWS, AND WHY THEY ARE ROWS. An offer is a statement by somebody else that costs this
 * node table space, airtime and -- once a transfer follows -- flash and battery, and how much of
 * that it is willing to spend depends on the SITE rather than on the build. A star where one
 * gateway is the only holder anybody hears from wants one answer; a mesh with four advertisers
 * wants another; and the node that needs its answer changed is the one in the field that cannot be
 * reflashed. These were build constants until 2026-12-11, and the per-origin share being half the
 * table meant a node could be told about four of its gateway's objects at a time -- which cost a
 * bench run and was nobody's bug.
 *
 * NONE OF THEM TAKES EFFECT AT A REBOOT. The application re-applies the policy on the content tick,
 * so a change bites on the next pass -- which is the whole point of a row over a constant. */
#define IOTDATA_NODE_CONFIG_ENTRIES_CONTENT(X) \
    X(CONTENT_ENABLED, IOTDATA_NODE_CFGID_CONTENT_ENABLED, BOOL, 0, 1, IOTDATA_NODE_CONFIG_CONTENT_ENABLED, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, "accept new content (what is held is kept either way)") \
    X(CONTENT_OFFERS_MAX, IOTDATA_NODE_CFGID_CONTENT_OFFERS_MAX, U8, 0, IOTDATA_NODE_CONFIG_CONTENT_OFFERS_LIMIT, IOTDATA_NODE_CONFIG_CONTENT_OFFERS_MAX, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "offer rows this node will fill (0 = hold none, NOT the whole table)") \
    X(CONTENT_OFFERS_ORIGIN_PCT, IOTDATA_NODE_CFGID_CONTENT_OFFERS_ORIGIN_PCT, U8, 0, 100, IOTDATA_NODE_CONFIG_CONTENT_OFFERS_ORIGIN_PCT, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "one station's share of that, percent (100 = all, 0 = refuse every foreign offer)") \
    X(CONTENT_OFFERS_EXPIRE_M, IOTDATA_NODE_CFGID_CONTENT_OFFERS_EXPIRE_M, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_CONTENT_OFFERS_EXPIRE_M, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "forget a HEARD offer older than this, whatever it claimed (0 = off)") \
    X(CONTENT_OFFERS_FULL, IOTDATA_NODE_CFGID_CONTENT_OFFERS_FULL, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_CONTENT_OFFERS_FULL, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "when a cap bites: rule in the low nibble (0 refuse, 1 oldest, 2 newest) | 0x10 keep claimed | 0x20 keep held") \
    X(CONTENT_OFFERS_DUP, IOTDATA_NODE_CFGID_CONTENT_OFFERS_DUP, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_CONTENT_OFFERS_DUP, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "one file offered in several encodings: which packing to keep (0 all, 1 smallest, 2 largest, 3 first heard, 4 last heard)") \
    X(CONTENT_TRANSFER_REASK_S, IOTDATA_NODE_CFGID_CONTENT_TRANSFER_REASK_S, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_REASK_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "ask a holder again after this much quiet, seconds (0 = the build's)") \
    X(CONTENT_TRANSFER_ROUNDTRIP_S, IOTDATA_NODE_CFGID_CONTENT_TRANSFER_ROUNDTRIP_S, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_ROUNDTRIP_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "what one exchange needs, seconds -- the holder's drain tick, not the air (0 = the build's)") \
    X(CONTENT_TRANSFER_STALL_S, IOTDATA_NODE_CFGID_CONTENT_TRANSFER_STALL_S, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_STALL_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "abandon a transfer after this much quiet, seconds -- raised if it cannot admit two re-asks (0 = the build's)")

/* TWO SWITCHES AND NOT ONE, because holding a bundle and running it are different risks. A relay is
   a useful place to park a firmware image for the nodes behind it, and whether it HOLDS one is a
   question about flash; whether it RUNS one is a question about whether you are prepared for that
   node to reboot into something new tonight. A cautious rollout turns this off across a fleet,
   loads the bundle everywhere, and turns it back on a few nodes at a time.
 *
 * It is also the brake. A bundle already sitting on a hundred nodes that turns out to be bad is
 * stopped by this row, over the air, without having to reach any of their flash. */
#define IOTDATA_NODE_CONFIG_ENTRIES_CONTENT_OTA(X) \
    X(CONTENT_OTA_ENABLED, IOTDATA_NODE_CFGID_CONTENT_OTA_ENABLED, BOOL, 0, 1, IOTDATA_NODE_CONFIG_CONTENT_OTA_ENABLED, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "apply a firmware bundle that is held (holding one is CONTENT_ENABLED)")

/* 0x110-0x11F -- only when the backend is a directory; see why not 0x100 above */
#define IOTDATA_NODE_CONFIG_ENTRIES_CONTENT_FILE(X) \
    X(CONTENT_FILE_DIRECTORY, IOTDATA_NODE_CFGID_CONTENT_FILE_DIRECTORY, STRING, 1, IOTDATA_NODE_CONFIG_CONTENT_FILE_DIRECTORY_MAX, IOTDATA_NODE_CONFIG_CONTENT_FILE_DIRECTORY, \
      IOTDATA_NODE_CONFIG_FLAG_LOCAL | IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, "content file directory") \
    X(CONTENT_FILE_MAX_BYTES, IOTDATA_NODE_CFGID_CONTENT_FILE_MAX_BYTES, U32, 0, 0xFFFFFFFF, IOTDATA_NODE_CONFIG_CONTENT_FILE_MAX_BYTES, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_CONTENT_NOTIFY, \
      "content bytes the directory may hold (0 = the filesystem's own free space)")

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_CONTENT_H */
