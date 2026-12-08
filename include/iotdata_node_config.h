#ifndef IOTDATA_NODE_CONFIG_TYPES_H
#define IOTDATA_NODE_CONFIG_TYPES_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_config.h - what the DEVICE is set to: the application's own settable parameters.
//
// NOT SETTINGS. SETTINGS is what the PROTOCOL is set to -- station id, reporting schedule, receive
// schedule -- it is the same on every node, and the library owns it. This is the device's own, it
// differs on every device, and the library knows nothing about what any entry MEANS.
//
// THE TABLE IS COMPILED IN, and the header is included TWICE:
//
//     #include "iotdata_node_config.h"     // the types, so a handler can be written
//
//     static bool on_channel(const iotdata_node_config_row_t *r, const iotdata_node_config_value_t *was,
//                            const iotdata_node_config_info_t *i) { ... }
//
//     #define IOTDATA_NODE_CONFIG_ENTRIES(X)
//         X(SENSOR_TX_PERIOD_S, 0x001, U16, 10, 3600, 60, 0,                         NULL, NULL, "how often a reading goes out")
//         X(LORA_CHANNEL,       0x002, U8,  0,  83,   23, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, on_channel, "the radio channel")
//     #include "iotdata_node_config.h"     // now the table, the ids and the accessors
//
// (each X line ends with a backslash in real code; they are omitted here so this stays a comment)
//
// ONE TRANSLATION UNIT. The expansion defines a STATIC table and a STATIC value array, so a second
// .c file including it gets a second, independent copy -- two halves of one device disagreeing
// about its own settings, silently. These apps are single-TU by construction (app.c #includes what
// it needs), which is what makes the compiled-in table affordable; an app that is not must put the
// table in one file and reach it through accessors from the others.
//
// THE GENERATED NAMES ARE IOTDATA_NODE_CFG_*, not IOTDATA_NODE_CONFIG_*. The latter is already the
// compile-time knob namespace (iotdata_config.h), and an entry named after one of those knobs --
// LORA_CHANNEL, say -- would otherwise expand an existing #define into the middle of an enum.
//
// Compiled in rather than registered, because that is what lets an accessor be TYPE-CHECKED: the id
// carries its type as a sibling macro, so config_get_u16(LORA_CHANNEL) fails to BUILD rather than
// returning a wrong answer at three in the morning. For the same reason the accessors assert rather
// than returning bool+out-param -- with a compiled-in table a missing id is a build error, never a
// runtime condition, and every call site would otherwise carry a branch that can never be taken.
//
// TWO WAYS TO CONSUME A VALUE, and a device wants both:
//
//   READ IT WHEN YOU NEED IT   config_get_u16(SENSOR_TX_PERIOD_S) in the loop that uses it. No
//                              cached global, so a change is picked up by construction and there is
//                              no third place for the value to go stale.
//
//   BE TOLD IT CHANGED         a notify handler, for anything that cannot simply be re-read: a
//                              radio that must be reconfigured, a buffer that must be re-sized.
//                              Reading it every time would not help -- the ACT is what matters.
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <assert.h>

// -----------------------------------------------------------------------------------------------------------------------------------------
// RECORD -- A PLAIN KVR ENTRY: [key:u8][vlen:u8][type:u8][value ...], and it is the SAME shape in
// the datastore and on the wire.
//
// IT WAS [id:12][type:4][value] UNTIL 2026-12-06, a 16-bit word of its own invention, and CONFIG
// was the one node TLV that was not a kvr. Three things came of normalising it:
//
//   ONE DECODER FOR THE WHOLE NODE PROTOCOL. CONFIG stops being the exception to "node TLVs are
//   FMT_RAW carrying a kvr" (iotdata_node.h), and a row id becomes an ordinary 8-bit kvr KEY -- so
//   a selection of rows is a list of bytes like every other subject's, and a reporting rule's key
//   window can finally address config rows. iotdata_node_select_has_id16() existed for this one
//   caller and is gone with it.
//
//   IT IS SELF-DELIMITING FOREVER, not just for the types we have today. The old record derived
//   its length from the TYPE NIBBLE, so types 0xC..0xF -- the spare ones -- made record_peek()
//   return 0, "unreadable: stop rather than guess where the next record begins", and no later
//   record could be found either. One unknown type blinded a reader to the whole rest of the
//   image. `vlen` is the length, so an unknown type is skipped and the walk goes on. (Same class
//   of bug as blackbox finding 38, and the same fix: say the length, do not infer it.)
//
//   THE KEY SPACE IS 8 BITS AND HALVES AT 0x80, like every other space in this protocol. 0x00..0x7F
//   is where the platform's offered blocks sit (mesh, mqtt, bbox, content ...) by CONVENTION rather
//   than reservation -- the way kvr itself is offered -- and 0x80..0xFF is the device's own and is
//   never claimed, so an app that later adopts a block cannot collide with it.
//
// NO TYPE ON THE WIRE, AND THE VALUE IS OPAQUE. A plain kvr is key, length, value and nothing else,
// and that is all a CONFIG record is: the type is INFERRED FROM THE TABLE by the only party that
// has one. A node reading a write looks the key up and knows the width it expects; a write whose
// length disagrees is refused there, which is also the only place that knows the bounds.
//
// IT WAS BRIEFLY [type:u8][value] (2026-12-06, same day, not shipped), on the argument that a
// gateway holding another node's rows -- never compiled into it -- could then render them typed.
// Matt's call, and the right one: *"that's just inventing an extra bit of data that might not be
// necessary as the type is inferred from the config. i know that makes the data opaque, but it goes
// with the protocol's intent to be as compact and efficient as possible."* A byte per row on an
// LPWAN, spent on something one reader finds convenient, is not a trade this protocol makes.
//
// WHAT THAT COSTS, SAID PLAINLY: a reader with no table for the node can report a row's id and its
// BYTES, and nothing about their meaning -- so the gateway publishes text where the bytes look like
// text and hex otherwise. A manager that wants more needs the row table, which it already needs for
// names, units and ranges.
//
// AND THE RECORD IS THE SAME SIZE IT ALWAYS WAS: 2 + w for a fixed-width row, and 2 + n for a
// string, which used to carry a length byte of its own and now gets it from `vlen`.
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CONFIG_TYPE_BOOL   0x0
#define IOTDATA_NODE_CONFIG_TYPE_U8     0x1
#define IOTDATA_NODE_CONFIG_TYPE_I8     0x2
#define IOTDATA_NODE_CONFIG_TYPE_U16    0x3
#define IOTDATA_NODE_CONFIG_TYPE_I16    0x4
#define IOTDATA_NODE_CONFIG_TYPE_U32    0x5
#define IOTDATA_NODE_CONFIG_TYPE_I32    0x6
#define IOTDATA_NODE_CONFIG_TYPE_U64    0x7
#define IOTDATA_NODE_CONFIG_TYPE_I64    0x8
#define IOTDATA_NODE_CONFIG_TYPE_FLOAT  0x9
#define IOTDATA_NODE_CONFIG_TYPE_STRING 0xA
#define IOTDATA_NODE_CONFIG_TYPE_BLOB   0xB
/* 0xC..0xF spare */

/* IOTDATA_NODE_CONFIG_ID_MAX and _ID_PROPRIETARY MOVED TO iotdata_node.h (2026-11-26), beside
   CONFIG's scope and for the same reason the scope is there: a row's id space is what goes ON THE
   WIRE, so it is the protocol's statement and not this module's. The control vocabulary needs it
   too -- to refuse a row id that cannot exist -- and it cannot see this header. */

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE FRAMING, named rather than spelled 2 at six call sites: the key and the length. A record is
   HEAD + the value's own bytes, and the value is the row's bytes alone. */
#define IOTDATA_NODE_CONFIG_RECORD_HEAD 2u

/* THE LONGEST STRING A ROW MAY DECLARE, which is `vlen`'s own ceiling. Asserted per row in the
   expansion below, so a row declaring more is a BUILD failure and not a frame that truncates in the
   field -- which is the guard that matters, whatever the number happens to be. */
#define IOTDATA_NODE_CONFIG_STRING_MAX  255u

/* THE OFFERED MAP, which is where the platform's own blocks sit in the lower half (2026-12-06, with
   the 8-bit key). IT IS A CONVENTION AND NOT A RESERVATION: an application includes the blocks it
   uses and inherits their ids, so one manager's row table reads the same row on every node in a
   fleet -- which is the whole value of allocating them centrally, and all the protocol claims.
 *
 *   0x00..0x02  down        0x38..0x3E  mqtt        0x58..0x5F  cart
 *   0x08..0x10  lora (E22)  0x40..0x46  ddup        0x60..0x64  battery
 *   0x18..0x33  mesh        0x48..0x4D  blackbox    0x68..0x6B  content
 *                           0x50..0x54  stat
 *   0x6C..0x7F  unspent, for offered blocks yet to be written
 *   0x80..0xFF  THE DEVICE'S OWN, never claimed here
 *
 * EIGHTY-TWO ROWS WERE RENUMBERED TO BUILD IT, and it is worth saying why rather than only what.
 * They were nibble-aligned across 0x020..0x111 -- twelve bits, four of those ids above the byte, and
 * forty-four of them above 0x80, which is to say sitting in what is now the device's half. A device
 * with no room of its own is what the split exists to prevent, so the blocks came down and the
 * spacing tightened from sixteen to eight. Two guards make the move safe rather than hopeful: the
 * duplicate-case switch above, which refuses two rows sharing an id at BUILD time, and the per-row
 * assert below, which refuses an id that will not fit a key.
 *
 * AND THE SAVED IMAGE IS DISCARDED, NOT REINTERPRETED, which the format marker by the store key
 * takes care of -- because a renumber is exactly the change where an old image's bytes would still
 * parse and mean something else.
 */

static inline uint8_t iotdata_node_config_type_size(const uint8_t type) {
    switch (type) {
    case IOTDATA_NODE_CONFIG_TYPE_BOOL:
    case IOTDATA_NODE_CONFIG_TYPE_U8:
    case IOTDATA_NODE_CONFIG_TYPE_I8:
        return 1;
    case IOTDATA_NODE_CONFIG_TYPE_U16:
    case IOTDATA_NODE_CONFIG_TYPE_I16:
        return 2;
    case IOTDATA_NODE_CONFIG_TYPE_U32:
    case IOTDATA_NODE_CONFIG_TYPE_I32:
    case IOTDATA_NODE_CONFIG_TYPE_FLOAT:
        return 4;
    case IOTDATA_NODE_CONFIG_TYPE_U64:
    case IOTDATA_NODE_CONFIG_TYPE_I64:
        return 8;
    default:
        return 0; /* variable: string and blob */
    }
}

static inline bool iotdata_node_config_type_is_signed(const uint8_t type) {
    return type == IOTDATA_NODE_CONFIG_TYPE_I8 || type == IOTDATA_NODE_CONFIG_TYPE_I16 || type == IOTDATA_NODE_CONFIG_TYPE_I32 || type == IOTDATA_NODE_CONFIG_TYPE_I64;
}

/* IS THIS TYPE'S VALUE ITS OWN LENGTH? -- a STRING or a BLOB, which share every storage path in this
   file and differ only in whether the bytes are TEXT.
 *
 * BLOB was defined and refused until 2026-12-07, with the note *"the same storage question with no
 * caller to answer it."* The caller arrived: the SETTINGS lift (I.17) needs `report` and `filter` as
 * ordinary rows, and both are lists of fixed-size records rather than scalars. And the storage
 * question turned out to be already answered -- a BLOB is a STRING whose bytes nobody promised were
 * printable, so it takes the same fixed slot, the same length-as-bounds rule, the same borrow at
 * decode and copy at commit. Asking the question as a named predicate keeps the two in step: the
 * sites below are about STORAGE and must treat them alike, and the two that are about TEXT
 * (_fmt and _parse) still name STRING, which is how a reader can tell which kind of site it is in.
 *
 * SO A BLOB'S DEFAULT IS EMPTY, always. A default would otherwise need a length beside it, since
 * strlen() cannot measure bytes that may contain a zero -- and an empty list is the right default
 * for every caller there is: no filter rows, no report rules. The `df` column of a BLOB row is
 * written NULL and ignored. */
static inline bool iotdata_node_config_type_is_sized(const uint8_t type) {
    return type == IOTDATA_NODE_CONFIG_TYPE_STRING || type == IOTDATA_NODE_CONFIG_TYPE_BLOB;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// TABLE
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CONFIG_FLAG_NONE     0x00u
#define IOTDATA_NODE_CONFIG_FLAG_REBOOT   0x01u /* takes effect only after a restart                       */
#define IOTDATA_NODE_CONFIG_FLAG_READONLY 0x02u /* reportable, not writable: a fact rather than a setting  */
#define IOTDATA_NODE_CONFIG_FLAG_LOCAL    0x04u /* settable, but only from a local console/command line */
#define IOTDATA_NODE_CONFIG_FLAG_STARTUP  0x08u /* read before the configuration, e.g. config file itself */

typedef union {
    bool b;
    int64_t i;
    uint64_t u;
    float f;
    struct {
        const char *p;
        uint16_t len;
    } s;
} iotdata_node_config_value_t;

struct iotdata_node_config_row;
struct iotdata_node_config_update;

typedef struct {
    bool validation_only; /* a dry run: check, do not act                                   */
    bool version_changed; /* the persisted image was written by a different build           */
} iotdata_node_config_info_t;

/* Check one proposed value. NULL means "the standard check", which is the bounds. Runs on BOTH
   paths -- a value arriving typed over the air never parses, and must still be validated.
   It is handed the whole UPDATE, not just its own row, and that is what staging buys: "the minimum
   must not exceed the maximum" can only be checked once both proposed values are in hand. Use
   iotdata_node_config_update_peek() to read another entry as it WILL BE, which is its staged value if
   the same update touched it and its current one otherwise. `u` is NULL for a standalone check. */
typedef bool (*iotdata_node_config_validate_fn)(const struct iotdata_node_config_row *row, const iotdata_node_config_value_t *proposed, const struct iotdata_node_config_update *u);

/* Told AFTER the whole set is committed and saved. Cannot veto -- that is what validate is for --
   and returns whether a reboot is needed to make it real. This is where a radio gets reconfigured.
   Separate from validate because they run on different paths and at different times: one may reject
   and must not act, the other may act and cannot reject. */
typedef bool (*iotdata_node_config_notify_fn)(const struct iotdata_node_config_row *row, const iotdata_node_config_value_t *old, const iotdata_node_config_info_t *info);

/* -----------------------------------------------------------------------------------------------------------------------------------------
 * A ROW'S ADDRESS: `class/form/key`, packed into the id column
 *
 * A row id was a flat number hand-allocated out of one space, and the ten offered blocks sat in it
 * by convention -- `down` at 0x01.., `mesh` up to 0x33, `mqtt` at 0x3D.., and so on. That worked
 * while the blocks were few and it had two costs: adding a row to `mesh` was an allocation against
 * every other block, and the structure was invisible to everything except a reader of the header.
 *
 * SO THE ID IS NOW THE ADDRESS, three bytes of it:
 *
 *     [class:8][form:8][key:8]        IOTDATA_NODE_CFG_ADDR(DIAG, BBOX, 0x01)
 *
 * and each form's keys START AT ZERO AGAIN, which is the point -- a row joins `diag/bbox` without
 * consulting anything outside `diag/bbox`. The class and form bytes are the SETTINGS vocabulary's
 * own (iotdata_node.h), so one allocation serves the wire, the console, the store and this table.
 *
 * AN APPLICATION ROW HAS NO CLASS, and that is how the two halves tell themselves apart: write a
 * bare number in the id column and the class byte is zero, which no class is. Those rows are
 * CONFIG's -- the application's own flat space, which the platform never claims -- and they encode
 * exactly as they always did. So this change is ADDITIVE: an un-converted row still compiles, still
 * works, and still travels as a CONFIG key, which is what made it possible to move the ten blocks
 * one at a time with the tree green in between.
 * ----------------------------------------------------------------------------------------------------------------------------------------- */

#define IOTDATA_NODE_CFG_ADDR(cls, form, key) (((uint32_t)(IOTDATA_NODE_SETTINGS_CLASS_##cls) << 16) | ((uint32_t)(IOTDATA_NODE_SETTINGS_FORM_##cls##_##form) << 8) | ((uint32_t)(key) & 0xFFu))

static inline uint8_t iotdata_node_config_addr_class(const uint32_t id) {
    return (uint8_t)(id >> 16);
}
static inline uint8_t iotdata_node_config_addr_form(const uint32_t id) {
    return (uint8_t)(id >> 8);
}
static inline uint8_t iotdata_node_config_addr_key(const uint32_t id) {
    return (uint8_t)id;
}
/* IS THIS ROW THE PLATFORM'S, travelling as SETTINGS? Asked as a predicate because "the class byte
   is not zero" is a protocol rule and not an arithmetic observation, and because every encoder,
   decoder and renderer has to make the same split. */
static inline bool iotdata_node_config_addr_is_platform(const uint32_t id) {
    return iotdata_node_config_addr_class(id) != 0u;
}

typedef struct iotdata_node_config_row {
    uint32_t id; /* a PACKED ADDRESS since 2026-12-07 -- see IOTDATA_NODE_CFG_ADDR */
    uint8_t type;
    uint8_t flags;
    const char *name;
    iotdata_node_config_value_t min, max, dflt;
    iotdata_node_config_validate_fn validate;
    iotdata_node_config_notify_fn notify;
    const char *help;
    uint16_t sidx; /* slot for STRING row */
} iotdata_node_config_row_t;

#endif /* IOTDATA_NODE_CONFIG_TYPES_H */

// -----------------------------------------------------------------------------------------------------------------------------------------
// EXPANSION
//
// One X-macro list becomes four things: the ids, a TYPE sibling per id, an index per id, and the
// table itself. The TYPE sibling is the whole point -- it is what a typed accessor can assert on.
//
// A SCALAR LIVES IN THE UNION; A STRING GETS A SLOT SIZED BY ITS OWN max.
//
// The union is a value, not a buffer, so a mutable string needs somewhere to live. The expansion
// declares one struct member per STRING row, `char NAME[max + 1]` -- so a row that says it holds a
// 31-character client id costs 32 bytes and a row that says it holds a 255-character URL costs 256.
// All members are char arrays, so the struct has alignment 1 and its sizeof is the exact sum.
//
// THE SAME NUMBER BOUNDS IT AND SIZES IT. `max` is the length a write is validated against and the
// storage that write lands in -- one declaration, so they cannot disagree. A flat per-row maximum
// would be the obvious alternative and is worse both ways: too small and it truncates a URL or a
// path, which is a config that looks like it worked; too large and every short row pays for it.
//
// A BUMP POOL IS THE OTHER SHAPE, and is what the gateway's own file loader does. That one parses
// once at startup and never writes again, so orphaning the old string on an overwrite is bounded.
// This table is written over the air for as long as the node runs, so a pool that never reclaims
// is a slow leak with a reboot at the end of it, and one that does reclaim has to repack and loses
// the per-row bound. Fixed slots cannot fragment, cannot run out, and cost a compile-time number.
//
// BLOB is still refused: the same storage question with no caller to answer it.
// -----------------------------------------------------------------------------------------------------------------------------------------

#if defined(IOTDATA_NODE_CONFIG_ENTRIES) && !defined(IOTDATA_NODE_CONFIG_EXPANDED)
#define IOTDATA_NODE_CONFIG_EXPANDED

/* Bounds are always numeric -- a string's are its LENGTH -- so they need only the three families. */
#define _IOTDATA_NODE_CFG_B_BOOL(x)                                  { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_B_U8(x)                                    { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_B_U16(x)                                   { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_B_U32(x)                                   { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_B_U64(x)                                   { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_B_I8(x)                                    { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_B_I16(x)                                   { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_B_I32(x)                                   { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_B_I64(x)                                   { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_B_FLOAT(x)                                 { .f = (float)(x) }
#define _IOTDATA_NODE_CFG_B_STRING(x)                                { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_B_BLOB(x)                                  { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_B(t, x)                                    _IOTDATA_NODE_CFG_B_##t(x)

#define _IOTDATA_NODE_CFG_D_BOOL(x)                                  { .b = (bool)(x) }
#define _IOTDATA_NODE_CFG_D_U8(x)                                    { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_D_U16(x)                                   { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_D_U32(x)                                   { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_D_U64(x)                                   { .u = (uint64_t)(x) }
#define _IOTDATA_NODE_CFG_D_I8(x)                                    { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_D_I16(x)                                   { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_D_I32(x)                                   { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_D_I64(x)                                   { .i = (int64_t)(x) }
#define _IOTDATA_NODE_CFG_D_FLOAT(x)                                 { .f = (float)(x) }
#define _IOTDATA_NODE_CFG_D_STRING(x)                                { .s = { (x), 0 } }
/* EMPTY, WHATEVER THE COLUMN SAYS, and the argument is ignored on purpose: a blob default would
   need a length beside it (strlen cannot measure bytes that may hold a zero), and an empty list is
   the right default for every caller there is. Write NULL in the `df` column of a BLOB row. */
#define _IOTDATA_NODE_CFG_D_BLOB(x)                                  { .s = { NULL, 0 } }
#define _IOTDATA_NODE_CFG_D(t, x)                                    _IOTDATA_NODE_CFG_D_##t(x)

#define _IOTDATA_NODE_CFG_ID(n, id, t, mn, mx, df, fl, va, no, hp)   IOTDATA_NODE_CFG_##n = (id),
#define _IOTDATA_NODE_CFG_TYPE(n, id, t, mn, mx, df, fl, va, no, hp) IOTDATA_NODE_CFG_##n##__TYPE = IOTDATA_NODE_CONFIG_TYPE_##t,
#define _IOTDATA_NODE_CFG_S_BOOL(a, b)
#define _IOTDATA_NODE_CFG_S_U8(a, b)
#define _IOTDATA_NODE_CFG_S_U16(a, b)
#define _IOTDATA_NODE_CFG_S_U32(a, b)
#define _IOTDATA_NODE_CFG_S_U64(a, b)
#define _IOTDATA_NODE_CFG_S_I8(a, b)
#define _IOTDATA_NODE_CFG_S_I16(a, b)
#define _IOTDATA_NODE_CFG_S_I32(a, b)
#define _IOTDATA_NODE_CFG_S_I64(a, b)
#define _IOTDATA_NODE_CFG_S_FLOAT(a, b)
#define _IOTDATA_NODE_CFG_S_BLOB(a, b)

#define _IOTDATA_NODE_CFG_SIX_STRING(n, mx)                         IOTDATA_NODE_CFG_SIX_##n,
#define _IOTDATA_NODE_CFG_SIX_BLOB(n, mx)                           IOTDATA_NODE_CFG_SIX_##n,
#define _IOTDATA_NODE_CFG_SIX_BOOL                                  _IOTDATA_NODE_CFG_S_BOOL
#define _IOTDATA_NODE_CFG_SIX_U8                                    _IOTDATA_NODE_CFG_S_U8
#define _IOTDATA_NODE_CFG_SIX_U16                                   _IOTDATA_NODE_CFG_S_U16
#define _IOTDATA_NODE_CFG_SIX_U32                                   _IOTDATA_NODE_CFG_S_U32
#define _IOTDATA_NODE_CFG_SIX_U64                                   _IOTDATA_NODE_CFG_S_U64
#define _IOTDATA_NODE_CFG_SIX_I8                                    _IOTDATA_NODE_CFG_S_I8
#define _IOTDATA_NODE_CFG_SIX_I16                                   _IOTDATA_NODE_CFG_S_I16
#define _IOTDATA_NODE_CFG_SIX_I32                                   _IOTDATA_NODE_CFG_S_I32
#define _IOTDATA_NODE_CFG_SIX_I64                                   _IOTDATA_NODE_CFG_S_I64
#define _IOTDATA_NODE_CFG_SIX_FLOAT                                 _IOTDATA_NODE_CFG_S_FLOAT
#define _IOTDATA_NODE_CFG_SIX(n, id, t, mn, mx, df, fl, va, no, hp) _IOTDATA_NODE_CFG_SIX_##t(n, mx)

#define _IOTDATA_NODE_CFG_SST_STRING(n, mx)                         char n[(mx) + 1];
/* THE SAME POOL AS A STRING, one spare byte and all: sharing it means one slot table, one index
   enum and one set of bounds rather than a parallel everything for the sake of a byte a row. */
#define _IOTDATA_NODE_CFG_SST_BLOB(n, mx)                           char n[(mx) + 1];
#define _IOTDATA_NODE_CFG_SST_BOOL                                  _IOTDATA_NODE_CFG_S_BOOL
#define _IOTDATA_NODE_CFG_SST_U8                                    _IOTDATA_NODE_CFG_S_U8
#define _IOTDATA_NODE_CFG_SST_U16                                   _IOTDATA_NODE_CFG_S_U16
#define _IOTDATA_NODE_CFG_SST_U32                                   _IOTDATA_NODE_CFG_S_U32
#define _IOTDATA_NODE_CFG_SST_U64                                   _IOTDATA_NODE_CFG_S_U64
#define _IOTDATA_NODE_CFG_SST_I8                                    _IOTDATA_NODE_CFG_S_I8
#define _IOTDATA_NODE_CFG_SST_I16                                   _IOTDATA_NODE_CFG_S_I16
#define _IOTDATA_NODE_CFG_SST_I32                                   _IOTDATA_NODE_CFG_S_I32
#define _IOTDATA_NODE_CFG_SST_I64                                   _IOTDATA_NODE_CFG_S_I64
#define _IOTDATA_NODE_CFG_SST_FLOAT                                 _IOTDATA_NODE_CFG_S_FLOAT
#define _IOTDATA_NODE_CFG_SST(n, id, t, mn, mx, df, fl, va, no, hp) _IOTDATA_NODE_CFG_SST_##t(n, mx)

#define _IOTDATA_NODE_CFG_SPT_STRING(n, mx)                         _iotdata_node_config_strings.n,
#define _IOTDATA_NODE_CFG_SPT_BLOB(n, mx)                           _iotdata_node_config_strings.n,
#define _IOTDATA_NODE_CFG_SPT_BOOL                                  _IOTDATA_NODE_CFG_S_BOOL
#define _IOTDATA_NODE_CFG_SPT_U8                                    _IOTDATA_NODE_CFG_S_U8
#define _IOTDATA_NODE_CFG_SPT_U16                                   _IOTDATA_NODE_CFG_S_U16
#define _IOTDATA_NODE_CFG_SPT_U32                                   _IOTDATA_NODE_CFG_S_U32
#define _IOTDATA_NODE_CFG_SPT_U64                                   _IOTDATA_NODE_CFG_S_U64
#define _IOTDATA_NODE_CFG_SPT_I8                                    _IOTDATA_NODE_CFG_S_I8
#define _IOTDATA_NODE_CFG_SPT_I16                                   _IOTDATA_NODE_CFG_S_I16
#define _IOTDATA_NODE_CFG_SPT_I32                                   _IOTDATA_NODE_CFG_S_I32
#define _IOTDATA_NODE_CFG_SPT_I64                                   _IOTDATA_NODE_CFG_S_I64
#define _IOTDATA_NODE_CFG_SPT_FLOAT                                 _IOTDATA_NODE_CFG_S_FLOAT
#define _IOTDATA_NODE_CFG_SPT(n, id, t, mn, mx, df, fl, va, no, hp) _IOTDATA_NODE_CFG_SPT_##t(n, mx)

#define _IOTDATA_NODE_CFG_SI_STRING(n)                              IOTDATA_NODE_CFG_SIX_##n
#define _IOTDATA_NODE_CFG_SI_BLOB(n)                                IOTDATA_NODE_CFG_SIX_##n
#define _IOTDATA_NODE_CFG_SI_BOOL(n)                                0
#define _IOTDATA_NODE_CFG_SI_U8(n)                                  0
#define _IOTDATA_NODE_CFG_SI_U16(n)                                 0
#define _IOTDATA_NODE_CFG_SI_U32(n)                                 0
#define _IOTDATA_NODE_CFG_SI_U64(n)                                 0
#define _IOTDATA_NODE_CFG_SI_I8(n)                                  0
#define _IOTDATA_NODE_CFG_SI_I16(n)                                 0
#define _IOTDATA_NODE_CFG_SI_I32(n)                                 0
#define _IOTDATA_NODE_CFG_SI_I64(n)                                 0
#define _IOTDATA_NODE_CFG_SI_FLOAT(n)                               0
#define _IOTDATA_NODE_CFG_SI(n, t)                                  _IOTDATA_NODE_CFG_SI_##t(n)

#define _IOTDATA_NODE_CFG_IX(n, id, t, mn, mx, df, fl, va, no, hp)  IOTDATA_NODE_CFG_IX_##n,
#define _IOTDATA_NODE_CFG_ROW(n, id, t, mn, mx, df, fl, va, no, hp) \
    { (id), IOTDATA_NODE_CONFIG_TYPE_##t, (fl), #n, _IOTDATA_NODE_CFG_B(t, mn), _IOTDATA_NODE_CFG_B(t, mx), _IOTDATA_NODE_CFG_D(t, df), va, no, (hp), _IOTDATA_NODE_CFG_SI(n, t) },

#define _IOTDATA_NODE_CFG_CASE(n, id, t, mn, mx, df, fl, va, no, hp) case (id):
__attribute__((unused)) static void _iotdata_node_config_ids_are_unique(const int x) {
    switch (x) {
        IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_CASE)
    default:
        break;
    }
}

/* AND EACH ROW FITS THE RECORD IT WILL BE WRITTEN INTO -- two facts the wire now depends on and
   neither of which the table itself states, so they are asserted per row at BUILD time rather than
   discovered as a truncated frame (2026-12-06, with the 8-bit kvr record):
     - an id is a kvr KEY, so it has to fit one. A row at 0x111 compiled perfectly well against the
       twelve-bit space and would now be written as key 0x11, silently landing on another row.
     - a STRING's length travels in `vlen`, so a declared max above a byte cannot be carried. No row
       declares one today; the assert is what keeps it that way. */
#define _IOTDATA_NODE_CFG_FITS(n, id, t, mn, mx, df, fl, va, no, hp) \
    /* THE KEY STILL HAS TO FIT A kvr KEY, and now there are two ways for it to: an APPLICATION row's \
       whole id is the key, so it must fit a byte on its own; a PLATFORM row's id is an address, and \
       what must fit is its LOW byte, which the pack already masks. Both halves are checked by the \
       same arithmetic -- the id above the key byte must be zero (application) or a class in the \
       platform block (0x40..0x7F), and nothing in between. \
       A ROW AT 0x111 IS STILL THE BUG THIS CATCHES: it would be written as key 0x11, silently \
       landing on another row -- which is why the check could not simply be widened to 24 bits. */ \
    static_assert((uint32_t)(id) <= (uint32_t)IOTDATA_NODE_CONFIG_ID_MAX || (((uint32_t)(id) >> 16) >= 0x40u && ((uint32_t)(id) >> 16) <= 0x7Fu), \
                  "config row " #n ": its id is neither an 8-bit application key nor a platform class/form/key address"); \
    /* SPELLED OUT RATHER THAN ASKED THROUGH type_is_sized(), because a static_assert needs a \
       constant expression and an inline call is not one. Keep the two in step by hand here. */ \
    static_assert((IOTDATA_NODE_CONFIG_TYPE_##t != IOTDATA_NODE_CONFIG_TYPE_STRING && IOTDATA_NODE_CONFIG_TYPE_##t != IOTDATA_NODE_CONFIG_TYPE_BLOB) || (mx) <= (int)IOTDATA_NODE_CONFIG_STRING_MAX, \
                  "config row " #n ": a STRING or BLOB max above 255 cannot carry its length in the record's vlen");
IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_FITS)

enum {
    IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_ID) _IOTDATA_NODE_CFG_ID_END
};
enum {
    IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_TYPE) _IOTDATA_NODE_CFG_TYPE_END
};
enum {
    IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_IX) IOTDATA_NODE_CFG_COUNT
};
enum {
    IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_SIX) IOTDATA_NODE_CFG_STRING_COUNT
};

/* One member per string row, each the length that row declared. All char arrays, so alignment is 1
   and sizeof is the exact sum -- this struct IS the aggregate cost, and it is readable in a map. */
__attribute__((unused)) static struct {
    IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_SST)
    char _end[1]; /* a struct with no members is not C, and a table with no strings has none */
} _iotdata_node_config_strings;

/* One past the end, holding NULL. Sized that way so the initialiser is never empty either -- a
   table with no strings expands the entries to nothing and would otherwise leave `= { }`. */
static char *const _iotdata_node_config_string_slot[IOTDATA_NODE_CFG_STRING_COUNT + 1] = { IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_SPT) NULL };

static const iotdata_node_config_row_t iotdata_node_config_table[IOTDATA_NODE_CFG_COUNT] = { IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_ROW) };

/* A string row's storage, and how much of it there is. The capacity is the row's own `max`, which
   is also what a write is validated against -- read from the table rather than kept twice. */
static inline char *_iotdata_node_config_slot(const iotdata_node_config_row_t *const row) {
    return iotdata_node_config_type_is_sized(row->type) ? _iotdata_node_config_string_slot[row->sidx] : NULL;
}
static inline uint16_t _iotdata_node_config_slot_cap(const iotdata_node_config_row_t *const row) {
    return (uint16_t)row->max.u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// TEXT
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline const char *_iotdata_node_config_type_name(const uint8_t t) {
    switch (t) {
    case IOTDATA_NODE_CONFIG_TYPE_BOOL:
        return "bool";
    case IOTDATA_NODE_CONFIG_TYPE_U8:
        return "u8";
    case IOTDATA_NODE_CONFIG_TYPE_I8:
        return "i8";
    case IOTDATA_NODE_CONFIG_TYPE_U16:
        return "u16";
    case IOTDATA_NODE_CONFIG_TYPE_I16:
        return "i16";
    case IOTDATA_NODE_CONFIG_TYPE_U32:
        return "u32";
    case IOTDATA_NODE_CONFIG_TYPE_I32:
        return "i32";
    case IOTDATA_NODE_CONFIG_TYPE_U64:
        return "u64";
    case IOTDATA_NODE_CONFIG_TYPE_I64:
        return "i64";
    case IOTDATA_NODE_CONFIG_TYPE_FLOAT:
        return "float";
    case IOTDATA_NODE_CONFIG_TYPE_STRING:
        return "string";
    case IOTDATA_NODE_CONFIG_TYPE_BLOB:
        return "blob";
    default:
        return "?";
    }
}

/* A BLOB'S TEXT FORM IS HEX, which is this protocol's standing answer for bytes it cannot name: a
   proprietary key renders as hex rather than being guessed at, and so does a value whose meaning
   lives in a form's own grammar. It is complete and it round-trips, which is what a text form owes a
   reader -- a NICER one (`3:0x537:block`) belongs to the row that knows the records, and arrives
   with its first caller rather than before it.
   TRUNCATION IS MARKED. A clamped number or string is still a plausible number or string; a clamped
   hex dump is a different value, so a cut one ends in `..` and cannot be pasted back by accident. */
static inline const char *_iotdata_node_config_fmt_hex(const uint8_t *const b, const size_t len, char *const out, const size_t size) {
    static const char hex[] = "0123456789ABCDEF";
    size_t at = 0;
    if (out == NULL || size == 0u)
        return "";
    for (size_t i = 0; b != NULL && i < len && at + 2u < size; i++) {
        out[at++] = hex[(b[i] >> 4) & 0x0Fu];
        out[at++] = hex[b[i] & 0x0Fu];
    }
    if (b != NULL && at < len * 2u && size >= 3u) /* did not all fit */
        at = (at > size - 3u ? size - 3u : at), out[at++] = '.', out[at++] = '.';
    out[at] = '\0';
    return out;
}

static inline const char *_iotdata_node_config_fmt(const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v, char *const out, const size_t size) {
    assert(row);
    if (row->type == IOTDATA_NODE_CONFIG_TYPE_BLOB)
        return _iotdata_node_config_fmt_hex((const uint8_t *)v->s.p, v->s.len, out, size);
    if (row->type == IOTDATA_NODE_CONFIG_TYPE_STRING) /* quoted, so an empty one and a missing one differ on sight */
        return snprintf_inline(out, size, "\"%s\"", v->s.p ? v->s.p : "");
    if (row->type == IOTDATA_NODE_CONFIG_TYPE_BOOL)
        return snprintf_inline(out, size, "%s", v->b ? "true" : "false");
    else if (row->type == IOTDATA_NODE_CONFIG_TYPE_FLOAT)
        return snprintf_inline(out, size, "%.3f", (double)v->f);
    else if (iotdata_node_config_type_is_signed(row->type))
        return snprintf_inline(out, size, "%lld", (long long)v->i);
    else
        return snprintf_inline(out, size, "%llu", (unsigned long long)v->u);
}

/* One hex digit, or -1. Written out rather than reached for in <ctype.h>, which this header does not
   include and which would make the answer depend on a locale. */
static inline int _iotdata_node_config_hexit(const char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f')
        return ((c | 0x20) - 'a') + 10;
    return -1;
}

/* DECLARED HERE, DEFINED AFTER THE UPDATE STRUCT, because it reaches into that struct's arena
   and the struct is not complete until later in this file. */
static inline bool _iotdata_node_config_parse_blob(struct iotdata_node_config_update *const u, const char *const text, iotdata_node_config_value_t *const out);

/* THE UPDATE IS A PARAMETER because of the blob case alone, and it may be NULL for every other type
   -- a caller with no transaction in hand can still parse a number. A blob without one is refused,
   which is honest: there is nowhere to put the bytes. Both callers in this tree now open the update
   BEFORE parsing, which costs nothing and is the order the lifetime wants anyway. */
static inline bool _iotdata_node_config_parse_into(const iotdata_node_config_row_t *const row, const char *const text, iotdata_node_config_value_t *const out, struct iotdata_node_config_update *const u) {
    assert(row);
    char *end = NULL;
    *out = (iotdata_node_config_value_t){ 0 };
    if (row->type == IOTDATA_NODE_CONFIG_TYPE_BLOB)
        return _iotdata_node_config_parse_blob(u, text, out);
    if (row->type == IOTDATA_NODE_CONFIG_TYPE_STRING) {
        /* BORROWED from the caller's argv, which is why the commit copies. The LENGTH is not
           checked here -- that is a bound, and staging is where a value meets its bounds. */
        out->s.p = text;
        out->s.len = (uint16_t)strlen(text);
        return true;
    }
    if (row->type == IOTDATA_NODE_CONFIG_TYPE_BOOL) {
        if (!strcmp(text, "true") || !strcmp(text, "on") || !strcmp(text, "yes") || !strcmp(text, "1"))
            out->b = true;
        else if (!strcmp(text, "false") || !strcmp(text, "off") || !strcmp(text, "no") || !strcmp(text, "0"))
            out->b = false;
        else
            return false;
        return true;
    }
    if (row->type == IOTDATA_NODE_CONFIG_TYPE_FLOAT)
        out->f = strtof(text, &end);
    else if (iotdata_node_config_type_is_signed(row->type))
        out->i = (int64_t)strtoll(text, &end, 0);
    else if (text[0] == '-')
        return false; /* strtoull would wrap it into something enormous and comfortably in range */
    else
        out->u = (uint64_t)strtoull(text, &end, 0);
    return end && *end == '\0' && end != text;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// STORE
//
// Fixed-size in RAM so a read is an array index, self-describing on disk so adding or removing an
// entry does not wipe the rest: the image is a sequence of the same [id|type][value] records the
// wire carries, and a load matches each one BY ID. A record whose type or width disagrees with the
// table is skipped and that entry defaults -- which is what makes a firmware change survivable.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_STORE_KEY
#define IOTDATA_NODE_CONFIG_STORE_KEY "config"
#endif

/* THE IMAGE SAYS WHAT FORMAT IT IS, in one leading byte (2026-12-06). It had no marker while there
   was only ever one format, and the day the record changed shape that became a problem: every node
   in the field holds an image written by the old build, and a reader assuming the new shape reads an
   old `[id:12][type:4]` word as a key and a length.
 *
 * IT HAPPENS TO FAIL SAFE AND THAT IS NOT GOOD ENOUGH. An old record's second byte is `(id << 4) |
   type`, which for every id this tree allocates lands on a vlen the new reader rejects -- so the walk
   would stop at the first record and every row default. The right answer, arrived at by luck, and
   silent with it: an operator would find a node back on its defaults with nothing saying why.
 *
 * SO THE MARKER IS CHECKED AND THE DISCARD IS DELIBERATE. 0xC0 cannot begin a valid old image: the
   first byte there is `id >> 4`, and the ids this tree allocates (0x020..0x111 before the renumber)
   put it in 0x02..0x11. Bump the marker for the next format change, and an old image is then refused
   by construction rather than by arithmetic that happens to work out. */
#define IOTDATA_NODE_CONFIG_IMAGE_MAGIC                              0xC0u
/* Ten bytes covers the widest fixed record (key + vlen + u64); a string adds its own declared max
   plus the head, and sizeof(_iotdata_node_config_strings) is exactly the sum of those maxima. */
#define IOTDATA_NODE_CONFIG_IMAGE_MAX                                (IOTDATA_NODE_CFG_COUNT * 10u + sizeof(_iotdata_node_config_strings) + 5u) /* +4 slack, +1 the format marker */

/* INITIALISED TO THE DEFAULTS AT COMPILE TIME, not left in .bss for iotdata_node_config_defaults() to
   fill. The two say the same thing, and the duplication is the point: a read that happens before
   anything has run -- from an init path ordered earlier than the load, say -- then returns the row's
   DEFAULT rather than zero. Zero is rarely a legal value for anything here and never says so; it
   reads as a plausible number and is acted on. The cost is these bytes moving from .bss to .data. */
#define _IOTDATA_NODE_CFG_DFLT(n, id, t, mn, mx, df, fl, va, no, hp) _IOTDATA_NODE_CFG_D(t, df),
static iotdata_node_config_value_t _iotdata_node_config_value[IOTDATA_NODE_CFG_COUNT] = { IOTDATA_NODE_CONFIG_ENTRIES(_IOTDATA_NODE_CFG_DFLT) };

/* THE X-MACRO HELPERS END HERE. They are expansion machinery, not interface: every one of them has
   done its work by this line, and a header that leaves them defined pushes a hundred names into
   every translation unit that includes it -- names short enough to collide with somebody else's.
   _IOTDATA_NODE_CONFIG_IS is deliberately NOT undefined: the typed accessors expand it at the call
   site, so it has to outlive this file. */
#undef _IOTDATA_NODE_CFG_B
#undef _IOTDATA_NODE_CFG_B_BLOB
#undef _IOTDATA_NODE_CFG_B_BOOL
#undef _IOTDATA_NODE_CFG_B_FLOAT
#undef _IOTDATA_NODE_CFG_B_I16
#undef _IOTDATA_NODE_CFG_B_I32
#undef _IOTDATA_NODE_CFG_B_I64
#undef _IOTDATA_NODE_CFG_B_I8
#undef _IOTDATA_NODE_CFG_B_STRING
#undef _IOTDATA_NODE_CFG_B_U16
#undef _IOTDATA_NODE_CFG_B_U32
#undef _IOTDATA_NODE_CFG_B_U64
#undef _IOTDATA_NODE_CFG_B_U8
#undef _IOTDATA_NODE_CFG_CASE
#undef _IOTDATA_NODE_CFG_D
#undef _IOTDATA_NODE_CFG_DFLT
#undef _IOTDATA_NODE_CFG_D_BLOB
#undef _IOTDATA_NODE_CFG_D_BOOL
#undef _IOTDATA_NODE_CFG_D_FLOAT
#undef _IOTDATA_NODE_CFG_D_I16
#undef _IOTDATA_NODE_CFG_D_I32
#undef _IOTDATA_NODE_CFG_D_I64
#undef _IOTDATA_NODE_CFG_D_I8
#undef _IOTDATA_NODE_CFG_D_STRING
#undef _IOTDATA_NODE_CFG_D_U16
#undef _IOTDATA_NODE_CFG_D_U32
#undef _IOTDATA_NODE_CFG_D_U64
#undef _IOTDATA_NODE_CFG_D_U8
#undef _IOTDATA_NODE_CFG_ID
#undef _IOTDATA_NODE_CFG_IX
#undef _IOTDATA_NODE_CFG_ROW
#undef _IOTDATA_NODE_CFG_SI
#undef _IOTDATA_NODE_CFG_SIX
#undef _IOTDATA_NODE_CFG_SIX_BLOB
#undef _IOTDATA_NODE_CFG_SIX_BOOL
#undef _IOTDATA_NODE_CFG_SIX_FLOAT
#undef _IOTDATA_NODE_CFG_SIX_I16
#undef _IOTDATA_NODE_CFG_SIX_I32
#undef _IOTDATA_NODE_CFG_SIX_I64
#undef _IOTDATA_NODE_CFG_SIX_I8
#undef _IOTDATA_NODE_CFG_SIX_STRING
#undef _IOTDATA_NODE_CFG_SIX_U16
#undef _IOTDATA_NODE_CFG_SIX_U32
#undef _IOTDATA_NODE_CFG_SIX_U64
#undef _IOTDATA_NODE_CFG_SIX_U8
#undef _IOTDATA_NODE_CFG_SI_BLOB
#undef _IOTDATA_NODE_CFG_SI_BOOL
#undef _IOTDATA_NODE_CFG_SI_FLOAT
#undef _IOTDATA_NODE_CFG_SI_I16
#undef _IOTDATA_NODE_CFG_SI_I32
#undef _IOTDATA_NODE_CFG_SI_I64
#undef _IOTDATA_NODE_CFG_SI_I8
#undef _IOTDATA_NODE_CFG_SI_STRING
#undef _IOTDATA_NODE_CFG_SI_U16
#undef _IOTDATA_NODE_CFG_SI_U32
#undef _IOTDATA_NODE_CFG_SI_U64
#undef _IOTDATA_NODE_CFG_SI_U8
#undef _IOTDATA_NODE_CFG_SPT
#undef _IOTDATA_NODE_CFG_SPT_BLOB
#undef _IOTDATA_NODE_CFG_SPT_BOOL
#undef _IOTDATA_NODE_CFG_SPT_FLOAT
#undef _IOTDATA_NODE_CFG_SPT_I16
#undef _IOTDATA_NODE_CFG_SPT_I32
#undef _IOTDATA_NODE_CFG_SPT_I64
#undef _IOTDATA_NODE_CFG_SPT_I8
#undef _IOTDATA_NODE_CFG_SPT_STRING
#undef _IOTDATA_NODE_CFG_SPT_U16
#undef _IOTDATA_NODE_CFG_SPT_U32
#undef _IOTDATA_NODE_CFG_SPT_U64
#undef _IOTDATA_NODE_CFG_SPT_U8
#undef _IOTDATA_NODE_CFG_SST
#undef _IOTDATA_NODE_CFG_SST_BLOB
#undef _IOTDATA_NODE_CFG_SST_BOOL
#undef _IOTDATA_NODE_CFG_SST_FLOAT
#undef _IOTDATA_NODE_CFG_SST_I16
#undef _IOTDATA_NODE_CFG_SST_I32
#undef _IOTDATA_NODE_CFG_SST_I64
#undef _IOTDATA_NODE_CFG_SST_I8
#undef _IOTDATA_NODE_CFG_SST_STRING
#undef _IOTDATA_NODE_CFG_SST_U16
#undef _IOTDATA_NODE_CFG_SST_U32
#undef _IOTDATA_NODE_CFG_SST_U64
#undef _IOTDATA_NODE_CFG_SST_U8
#undef _IOTDATA_NODE_CFG_S_BLOB
#undef _IOTDATA_NODE_CFG_S_BOOL
#undef _IOTDATA_NODE_CFG_S_FLOAT
#undef _IOTDATA_NODE_CFG_S_I16
#undef _IOTDATA_NODE_CFG_S_I32
#undef _IOTDATA_NODE_CFG_S_I64
#undef _IOTDATA_NODE_CFG_S_I8
#undef _IOTDATA_NODE_CFG_S_U16
#undef _IOTDATA_NODE_CFG_S_U32
#undef _IOTDATA_NODE_CFG_S_U64
#undef _IOTDATA_NODE_CFG_S_U8
#undef _IOTDATA_NODE_CFG_TYPE

// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * PINNED: stated on the command line, and so immutable for as long as this run lasts.
 *
 * THE ARGUMENT IS A FORCING FUNCTION. Someone standing at the machine said what this value is, and
 * a console write or a manager on the radio changing it afterwards would leave the running node
 * disagreeing with the command that started it -- and the next restart would silently undo their
 * change anyway, because the argument is still there. Refusing is the honest answer; the escape is
 * to restart without the argument.
 *
 * REFUSED FROM EVERYWHERE, local included. Matt's call, and the right one: the reason to pin is
 * usually that something about WHERE this is running makes the value not negotiable -- a port that
 * is this box's port, a station id an installer assigned -- and "not negotiable unless you are
 * sitting at the console" is a different, weaker claim than the one the operator made.
 *
 * NOT A FLAG ON THE ROW. A row's flags are what the BUILD says and are the same on every node; a
 * pin is what this INVOCATION says and differs between two boxes running the same binary. Keeping
 * them apart is why `conf` can show "readonly" and "pinned" as the different facts they are.
 */
static bool _iotdata_node_config_pinned[IOTDATA_NODE_CFG_COUNT];

static inline int iotdata_node_config_index(const uint32_t id) {
    for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++)
        if (iotdata_node_config_table[i].id == id)
            return i;
    return -1;
}

static inline int iotdata_node_config_index_by_name(const char *const what) {
    for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++) {
        const char *a = iotdata_node_config_table[i].name, *b = what;
        while (*a != '\0' && *b != '\0' && (((*a | 0x20) == (*b | 0x20)) || (*a == '_' && *b == '-')))
            a++, b++;
        if (*a == '\0' && *b == '\0')
            return i;
    }
    /* Then as an id: 0x-prefixed hex, or decimal. */
    const char *d = what;
    unsigned long id = 0;
    unsigned digits = 0;
    const bool hex = (d[0] == '0' && (d[1] == 'x' || d[1] == 'X'));
    if (hex)
        d += 2;
    for (; *d != '\0'; d++, digits++) {
        unsigned v;
        if (*d >= '0' && *d <= '9')
            v = (unsigned)(*d - '0');
        else if (hex && (*d | 0x20) >= 'a' && (*d | 0x20) <= 'f')
            v = (unsigned)((*d | 0x20) - 'a') + 10u;
        else
            return -1; /* not a number either */
        id = id * (hex ? 16u : 10u) + v;
        if (id > IOTDATA_NODE_CONFIG_ID_MAX)
            return -1;
    }
    return (digits > 0) ? iotdata_node_config_index((uint16_t)id) : -1;
}

static inline bool iotdata_node_config_pin(const uint32_t id) {
    const int i = iotdata_node_config_index(id);
    if (i < 0)
        return false;
    _iotdata_node_config_pinned[i] = true;
    return true;
}

static inline bool iotdata_node_config_is_pinned(const uint32_t id) {
    const int i = iotdata_node_config_index(id);
    return (i >= 0) && _iotdata_node_config_pinned[i];
}

static inline const char *iotdata_node_config_refusal(const uint32_t id, const bool remote) {
    const int i = iotdata_node_config_index(id);
    if (i < 0)
        return "not a setting this build has";
    if (_iotdata_node_config_pinned[i])
        return "pinned on the command line -- restart without that argument to change it";
    if ((iotdata_node_config_table[i].flags & IOTDATA_NODE_CONFIG_FLAG_READONLY) != 0u)
        return "read-only: a fact about this node, not a setting";
    if (remote && (iotdata_node_config_table[i].flags & IOTDATA_NODE_CONFIG_FLAG_LOCAL) != 0u)
        return "local-only: it cannot be written over the air";
    return NULL;
}

static inline const iotdata_node_config_row_t *iotdata_node_config_row(const uint32_t id) {
    const int i = iotdata_node_config_index(id);
    return (i < 0) ? NULL : &iotdata_node_config_table[i];
}

static inline void _iotdata_node_config_string_set(const int i, const char *const src, const size_t len) {
    const iotdata_node_config_row_t *const row = &iotdata_node_config_table[i];
    char *const slot = _iotdata_node_config_slot(row);
    if (slot) {
        const size_t cap = _iotdata_node_config_slot_cap(row);
        const size_t n = (len < cap) ? len : cap;
        if (src && n > 0)
            memcpy(slot, src, n);
        slot[n] = '\0';
        _iotdata_node_config_value[i].s.p = slot;
        _iotdata_node_config_value[i].s.len = (uint16_t)n;
    }
}

static inline void iotdata_node_config_defaults(void) {
    for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++) {
        _iotdata_node_config_value[i] = iotdata_node_config_table[i].dflt;
        if (iotdata_node_config_table[i].type == IOTDATA_NODE_CONFIG_TYPE_STRING) {
            const char *const d = iotdata_node_config_table[i].dflt.s.p;
            _iotdata_node_config_string_set(i, d, d ? strlen(d) : 0u);
        } else if (iotdata_node_config_table[i].type == IOTDATA_NODE_CONFIG_TYPE_BLOB)
            /* EMPTY, AND NOT MEASURED: strlen() cannot measure bytes that may contain a zero, so a
               blob default would need a length beside it in the row -- and an empty list is what
               every caller wants anyway (no filter rows, no report rules). See type_is_sized(). */
            _iotdata_node_config_string_set(i, NULL, 0u);
    }
}

/* THE OLD THREE-ARGUMENT NAME, kept because most callers parse a scalar and have no transaction to
   offer. A blob through this door is refused rather than mishandled. */
static inline bool _iotdata_node_config_parse(const iotdata_node_config_row_t *const row, const char *const text, iotdata_node_config_value_t *const out) {
    return _iotdata_node_config_parse_into(row, text, out, NULL);
}

static inline bool iotdata_node_config_validate(const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v, const struct iotdata_node_config_update *const u) {
    assert(row);
    if (v) {
        if (row->validate)
            return row->validate(row, v, u);
        if (iotdata_node_config_type_is_sized(row->type)) /* the bounds of a string or a blob are its LENGTH */
            return v->s.len >= row->min.u && v->s.len <= row->max.u;
        if (iotdata_node_config_type_is_signed(row->type))
            return v->i >= row->min.i && v->i <= row->max.i;
        if (row->type == IOTDATA_NODE_CONFIG_TYPE_FLOAT)
            return v->f >= row->min.f && v->f <= row->max.f;
        return v->u >= row->min.u && v->u <= row->max.u;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// READING
//
// Assert-style, and type-checked at COMPILE time: the id carries its type as a sibling enum, so
// iotdata_node_config_u16(LORA_CHANNEL) on a u8 row is a build error rather than a silent widening.
// With a compiled-in table a missing id cannot happen, so there is no bool+out-param and no branch
// at every call site that can never be taken.
// -----------------------------------------------------------------------------------------------------------------------------------------

#define _IOTDATA_NODE_CONFIG_IS(n, want) ((void)sizeof(char[1 - 2 * !((int)(IOTDATA_NODE_CFG_##n##__TYPE) == (int)(want))]))

#define iotdata_node_config_bool(n)      (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_BOOL), _iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].b)
#define iotdata_node_config_u8(n)        (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_U8), (uint8_t)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].u)
#define iotdata_node_config_u16(n)       (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_U16), (uint16_t)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].u)
#define iotdata_node_config_u32(n)       (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_U32), (uint32_t)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].u)
#define iotdata_node_config_i8(n)        (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_I8), (int8_t)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].i)
#define iotdata_node_config_i16(n)       (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_I16), (int16_t)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].i)
#define iotdata_node_config_i32(n)       (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_I32), (int32_t)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].i)
#define iotdata_node_config_float(n)     (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_FLOAT), _iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].f)
/* Always NUL-terminated and never NULL: a row that has never been written points at its own
   default, and one that has points at its slot. */
#define iotdata_node_config_string(n)    (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_STRING), (const char *)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].s.p)
/* A BLOB COMES AS A PAIR AND THE LENGTH IS THE AUTHORITY, which is the whole difference from a
   string: the bytes may contain a zero, so there is nothing to find a terminator with and reading
   one as a string would stop at the first record whose field happened to be 0. Two accessors rather
   than one struct return, so a caller that forgets the length does not compile into something that
   limps -- it does not compile at all. */
#define iotdata_node_config_blob(n)      (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_BLOB), (const uint8_t *)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].s.p)
#define iotdata_node_config_blob_len(n)  (_IOTDATA_NODE_CONFIG_IS(n, IOTDATA_NODE_CONFIG_TYPE_BLOB), (size_t)_iotdata_node_config_value[IOTDATA_NODE_CFG_IX_##n].s.len)

static inline bool iotdata_node_config_get(const uint32_t id, iotdata_node_config_value_t *const out) {
    const int i = iotdata_node_config_index(id);
    if (i >= 0 && out) {
        *out = _iotdata_node_config_value[i];
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// WRITING: BEGIN -> STAGE -> COMMIT -> notify
//
// THE WHOLE SET IS VALIDATED BEFORE ANY OF IT IS APPLIED. A rejection rejects EVERYTHING, because a
// half-applied set is worse than none: change a remote node's radio channel and its transmit power
// together, apply one, reject the other, and the node is unreachable and cannot be told so. There
// is deliberately no reject-this-one.
//
// Staging is also what makes CROSS-ENTRY validation possible at all -- "min must be below max" can
// only be checked once both proposed values are in hand, which is why validate sees the update and
// not just its own row.
//
// Notify runs AFTER the commit and the save, and cannot veto: by then it is true. It returns
// whether a reboot is needed, which is OR'd with the row's own flag -- the flag is necessary rather
// than advisory, because a row that validates entirely from its bounds has no handler to ask.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* The image encoder, defined below: the commit saves before it announces, so that a handler which
   acts on a change can never be told about one that failed to persist. */
static inline bool iotdata_node_config_save(datastore_t *ds);

/* WHERE A COMMIT PERSISTS TO, when the datastore blob is not the answer.
 *
 * The datastore is right for a node: an opaque image in NVS or a directory, written whole. It is
 * wrong for a host whose configuration is a file a person edits, where a write has to come back as
 * readable text beside the file it overrides rather than as a blob nothing can inspect. So the sink
 * is swappable, and the commit calls whichever is attached -- still BEFORE it announces, so the
 * rule that a handler is never told about a change that failed to persist holds either way. */
/* Handed the update that caused it, because a sink that writes a DELTA has to know which rows moved
   and cannot work it out afterwards: "differs from the default" is not the same question, and
   answering it instead sweeps up everything an operator put in their own file. By this point the
   update's `touched` has been narrowed to the rows that actually changed. */
typedef bool (*iotdata_node_config_saver_fn)(const struct iotdata_node_config_update *u);
static iotdata_node_config_saver_fn _iotdata_node_config_saver = NULL;
static inline void iotdata_node_config_saver_attach(const iotdata_node_config_saver_fn fn) {
    _iotdata_node_config_saver = fn;
}

/* Does a commit have anywhere to put it? EITHER sink counts, which is the point of there being two:
   a node persists through its datastore and a host through a file of its own, and something that
   only asked about the datastore would tell a host its writes were being thrown away. */
static inline bool iotdata_node_config_persists(const datastore_t *const ds) {
    return _iotdata_node_config_saver || ds;
}

/* WHERE A PARSED BLOB'S BYTES LIVE until the commit copies them into the slot.
 *
 * Every other type parses by BORROWING -- a staged string points at the caller's argv and the
 * commit's copy ends the borrow. A blob's text is hex, so its bytes do not exist anywhere until
 * something decodes them, and the holder has to live exactly as long as the staging does. That is
 * this, and the lifetime falls out for free: begin() empties it, commit() has copied out of it,
 * nothing outlives the update.
 *
 * AN ARENA RATHER THAN ONE SCRATCH, so TWO blob rows can be written in one transaction. That is not
 * hypothetical now that a kvr is the unit of integrity -- `report` and `filter` are both node rows,
 * an operator may reasonably set both at once, and a single scratch would silently have the second
 * overwrite the first before either was committed.
 *
 * SIZED BY THE STRING POOL, which is PROVABLY enough: that pool is the sum of every sized row's
 * maximum, blobs included, so a transaction cannot ask for more than it. Deliberately generous
 * rather than tuned -- the alternative is a compile-time number that refuses a legitimate write in
 * the field, which is the kind of limit nobody finds until it matters.
 *
 * AND A BUILD WITH NO SIZED ROWS GETS ALMOST NO ARENA, which is right rather than broken: with no
 * blob row in the table there is nothing that can need one, and a parse that asks anyway is refused.
 * (It reads like a bug the first time you meet it, which is why it is written down here.) */
typedef struct iotdata_node_config_update {
    iotdata_node_config_value_t staged[IOTDATA_NODE_CFG_COUNT];
    bool touched[IOTDATA_NODE_CFG_COUNT];
    bool rejected;
    bool remote;
    uint8_t count;
    uint8_t arena[sizeof(_iotdata_node_config_strings)];
    uint16_t arena_at;
} iotdata_node_config_update_t;

/* A BLOB FROM HEX, DECODED INTO THE UPDATE'S ARENA. The pair with _fmt's hex renderer, so what a
   node prints can be pasted back -- and an EMPTY text is an empty value rather than an error, which
   is how a list is cleared (`filter=` with nothing after it).
   ODD LENGTH IS REFUSED rather than padded: a nibble nobody wrote is a byte nobody meant. */
static inline bool _iotdata_node_config_parse_blob(struct iotdata_node_config_update *const u, const char *const text, iotdata_node_config_value_t *const out) {
    if (u == NULL || text == NULL)
        return false; /* no arena: a blob has nowhere to be decoded into. See the struct's note. */
    size_t n = strlen(text);
    if ((n & 1u) != 0u || n / 2u > IOTDATA_NODE_CONFIG_STRING_MAX || (size_t)u->arena_at + n / 2u > sizeof(u->arena))
        return false;
    uint8_t *const at = &u->arena[u->arena_at];
    for (size_t i = 0; i < n; i += 2u) {
        const int hi = _iotdata_node_config_hexit(text[i]), lo = _iotdata_node_config_hexit(text[i + 1u]);
        if (hi < 0 || lo < 0)
            return false;
        at[i / 2u] = (uint8_t)((unsigned)hi << 4 | (unsigned)lo);
    }
    u->arena_at = (uint16_t)(u->arena_at + n / 2u);
    out->s.p = (const char *)at;
    out->s.len = (uint16_t)(n / 2u);
    return true;
}

static inline bool iotdata_node_config_update_peek(const struct iotdata_node_config_update *const u, const uint32_t id, iotdata_node_config_value_t *const out) {
    assert(u);
    const int i = iotdata_node_config_index(id);
    if (i >= 0 && out) {
        *out = (u && u->touched[i]) ? u->staged[i] : _iotdata_node_config_value[i];
        return true;
    }
    return false;
}

static inline void iotdata_node_config_update_begin(iotdata_node_config_update_t *const u, bool remote) {
    assert(u);
    *u = (iotdata_node_config_update_t){ 0 }; /* `arena_at = 0` with it: a new transaction, a fresh arena */
    if (remote)
        u->remote = true;
}

static inline bool iotdata_node_config_update_stage(iotdata_node_config_update_t *const u, const uint32_t id, const iotdata_node_config_value_t *const v) {
    assert(u);
    if (v) {
        const int i = iotdata_node_config_index(id);
        /* staged FIRST, then validated, so a cross-entry check sees this value too */
        const bool was_touched = (i >= 0) && u->touched[i];
        iotdata_node_config_value_t was = { 0 };
        if (i >= 0) {
            was = u->staged[i];
            u->touched[i] = true;
            u->staged[i] = *v;
        }
        const uint8_t refuse = (uint8_t)(IOTDATA_NODE_CONFIG_FLAG_READONLY | (u->remote ? IOTDATA_NODE_CONFIG_FLAG_LOCAL : 0u));
        /* pinned is checked beside the flags and not among them: same refusal, different authority */
        if (i < 0 || _iotdata_node_config_pinned[i] || (iotdata_node_config_table[i].flags & refuse) != 0u || !iotdata_node_config_validate(&iotdata_node_config_table[i], v, u)) {
            if (i >= 0) {
                u->touched[i] = was_touched;
                u->staged[i] = was;
            }
            u->rejected = true;
            return false;
        } else {
            if (!was_touched)
                u->count++;
            return true;
        }
    }
    return false;
}

/* Everything staged, in one step: commit to the cache, write the image, then tell the handlers.
   Returns false if anything was rejected, in which case NOTHING was applied. */
static inline bool iotdata_node_config_update_commit(iotdata_node_config_update_t *const u, datastore_t *const ds, bool *const reboot_out) {
    assert(u);
    if (!u->rejected) {
        static iotdata_node_config_value_t was[IOTDATA_NODE_CFG_COUNT]; // XXX
        bool changed = false;
        /* `touched` is narrowed here from "the update named it" to "and it actually moved", which is
        what the announce loop below then reads. A string needs this because its slot is its home:
        the pointer never moves, so `was` cannot be compared against the new value afterwards -- the
        old bytes are gone the moment the slot is overwritten. Deciding it here, while both are still
        in hand, is the only place the comparison is honest. */
        for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++) {
            was[i] = _iotdata_node_config_value[i];
            if (u->touched[i]) {
                if (iotdata_node_config_type_is_sized(iotdata_node_config_table[i].type)) {
                    /* A STAGED STRING IS BORROWED: it points at the caller's buffer -- the console's argv,
                    a decoded TLV, a line off a config file. Staging one and committing it later would be
                    a use-after-free; every path commits inside the same call, and this copy is what ends
                    the borrow. */
                    u->touched[i] = !((_iotdata_node_config_value[i].s.len == u->staged[i].s.len) && _iotdata_node_config_value[i].s.p && u->staged[i].s.p &&
                                      !memcmp(_iotdata_node_config_value[i].s.p, u->staged[i].s.p, _iotdata_node_config_value[i].s.len));
                    if (u->touched[i]) {
                        _iotdata_node_config_string_set(i, u->staged[i].s.p, u->staged[i].s.len);
                        changed = true;
                    }
                } else {
                    u->touched[i] = (memcmp(&was[i], &u->staged[i], sizeof(was[i])) != 0);
                    if (u->touched[i]) {
                        _iotdata_node_config_value[i] = u->staged[i];
                        changed = true;
                    }
                }
            }
        }
        if (changed) {
            if (_iotdata_node_config_saver)
                (void)_iotdata_node_config_saver(u);
            else
                (void)iotdata_node_config_save(ds);
            bool reboot = false;
            for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++) {
                if (u->touched[i]) { /* narrowed above to "named AND moved" */
                    if ((iotdata_node_config_table[i].flags & IOTDATA_NODE_CONFIG_FLAG_REBOOT))
                        reboot = true;
                    if (iotdata_node_config_table[i].notify && iotdata_node_config_table[i].notify(&iotdata_node_config_table[i], &was[i], &(const iotdata_node_config_info_t){ .validation_only = false, .version_changed = false }))
                        reboot = true;
                }
            }
            if (reboot_out)
                *reboot_out = reboot;
        }
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE IMAGE: one encoder for the datastore and the wire
// -----------------------------------------------------------------------------------------------------------------------------------------

/* DECODE A VALUE AS A TYPE SAYS TO READ IT, which only a party holding the TABLE can do -- the type
   is not on the wire. Returns false, leaving `out` alone, when the bytes are the wrong WIDTH for the
   type: a u16 arriving in three bytes is not a u16, and guessing is how a wrong number gets acted
   on. A STRING is BORROWED from `raw`. */
static inline bool iotdata_node_config_value_decode(const uint8_t type, const uint8_t *const raw, const size_t rawlen, iotdata_node_config_value_t *const out) {
    if (raw == NULL || out == NULL)
        return false;
    iotdata_node_config_value_t v = { 0 };
    if (iotdata_node_config_type_is_sized(type)) {
        if (rawlen > IOTDATA_NODE_CONFIG_STRING_MAX)
            return false;
        v.s.p = (const char *)raw;
        v.s.len = (uint16_t)rawlen;
    } else {
        const uint8_t w = iotdata_node_config_type_size(type);
        if (w == 0u || rawlen != (size_t)w)
            return false; /* BLOB, a type with no width, or a width that disagrees */
        uint64_t bits = 0;
        for (uint8_t b = 0; b < w; b++)
            bits = (bits << 8) | raw[b];
        if (type == IOTDATA_NODE_CONFIG_TYPE_FLOAT) {
            const uint32_t f = (uint32_t)bits;
            memcpy(&v.f, &f, sizeof(float));
        } else if (iotdata_node_config_type_is_signed(type)) {
            const uint8_t shift = (uint8_t)(64u - 8u * w);
            v.i = (int64_t)(bits << shift) >> shift; /* sign-extend */
        } else if (type == IOTDATA_NODE_CONFIG_TYPE_BOOL)
            v.b = (bits != 0u);
        else
            v.u = bits;
    }
    *out = v;
    return true;
}

/* ONE RECORD'S FRAMING, AND NOTHING ELSE: its key, and its value BORROWED as bytes. This is all a
   reader without the table can have -- a gateway holding another node's rows, never compiled into
   it -- because the type is not on the wire and the bytes mean nothing without a row to read them
   against. Such a reader reports the id and the bytes; see node_json_config in the gateway.
 *
 * A LENGTH IS ALWAYS AVAILABLE, which is what the kvr framing buys: `vlen` says where the next
   record starts whether or not this one means anything here. So 0 means only that the FRAMING is
   broken -- a truncated buffer -- and NOTHING ELSE STOPS A WALK: a key this build has never heard of
   is skipped and the walk goes on.
 *
 * THE OLD SHAPE COULD NOT DO THAT. A record was [id:12][type:4][value] and its length came from the
   TYPE NIBBLE, so types 0xC..0xF -- the spare ones -- returned 0, "unreadable: stop rather than
   guess where the next record begins", and no later record could be found either. One future type
   blinded a reader to the whole rest of the image. (Same class of bug as blackbox finding 38, and
   the same fix: say the length, do not infer it.) */
static inline size_t iotdata_node_config_record_peek(const uint8_t *const buf, const size_t len, uint16_t *const id_out, const uint8_t **const val_out, uint8_t *const vlen_out) {
    if (buf == NULL || len < IOTDATA_NODE_CONFIG_RECORD_HEAD)
        return 0;
    const uint8_t vlen = buf[1];
    const size_t n = IOTDATA_NODE_CONFIG_RECORD_HEAD + (size_t)vlen;
    if (len < n)
        return 0; /* truncated: the framing itself is broken */
    if (id_out)
        *id_out = buf[0];
    if (val_out)
        *val_out = &buf[IOTDATA_NODE_CONFIG_RECORD_HEAD];
    if (vlen_out)
        *vlen_out = vlen;
    return n;
}

/* A record for THIS build: the value only for a row it HAS, read at the type its TABLE says -- and
   anything else skipped by its length, the ignore-unknown rule. Two ways a record is skipped and
   they are different facts: an unknown KEY (this build has no such row) and a WIDTH that disagrees
   with the row's type (a u16 arriving in three bytes). Both leave `index_out` at -1 and both advance
   by the record's own length.
 *
 * THE TABLE IS THE AUTHORITY ON TYPE, which is the whole reason nothing carries it on the wire: the
   receiver cannot be told a row's type by a sender, only its bytes, so there is no frame that can
   make it read a row as something it is not. Under the old framing a mismatched type nibble was
   checked against the table and rejected; now it cannot be expressed. */
static inline size_t iotdata_node_config_record_read(const uint8_t *const buf, const size_t len, uint16_t *const id_out, int *const index_out, iotdata_node_config_value_t *const val_out) {
    if (index_out)
        *index_out = -1;
    uint16_t id = 0;
    const uint8_t *raw = NULL;
    uint8_t vlen = 0;
    const size_t n = iotdata_node_config_record_peek(buf, len, &id, &raw, &vlen);
    if (n == 0)
        return 0;
    if (id_out)
        *id_out = id;
    const int i = iotdata_node_config_index(id);
    iotdata_node_config_value_t v = { 0 };
    if (i >= 0 && iotdata_node_config_value_decode(iotdata_node_config_table[i].type, raw, vlen, &v)) {
        if (val_out)
            *val_out = v;
        if (index_out)
            *index_out = i;
    }
    return n;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* A STRING IS COPIED INTO ITS SLOT, NOT BORROWED FROM THE RECORD, and that is a FIX and not a
   consequence of the reframing (2026-12-06).
 *
 * This assigned the value wholesale, so a loaded string left `s.p` pointing INTO
   _iotdata_node_config_buffer -- a buffer that is reused by the next save -- at bytes that are NOT
   NUL-terminated, since a record's length is its framing and never a terminator. Every reader of
   iotdata_node_config_string() then walked off the end of the value.
 *
 * IT PASSED FOR AS LONG AS IT DID BY ARITHMETIC COINCIDENCE. Under the old framing the next record
   began with `id >> 8`, and with ids below 0x100 that byte was 0x00 -- so the following record
   terminated the preceding string, for free, for every row in the tree. The kvr record begins with
   the key instead, 0x02 for the second row, and the same code walked straight on. A latent bug with
   a load-bearing accident holding it up; the accident is what changed.
 *
 * So the slot copy is the same one every other write path already used
   (_iotdata_node_config_string_set, which bounds by the row's own max and terminates). */
static inline size_t iotdata_node_config_decode_row(const uint8_t *const buf, const size_t len) {
    uint16_t id = 0;
    int i = -1;
    iotdata_node_config_value_t v;
    const size_t n = iotdata_node_config_record_read(buf, len, &id, &i, &v);
    if (n > 0 && i >= 0) {
        if (iotdata_node_config_type_is_sized(iotdata_node_config_table[i].type))
            _iotdata_node_config_string_set(i, v.s.p, v.s.len);
        else
            _iotdata_node_config_value[i] = v;
    }
    return n;
}

/* Append one entry as the kvr record [key][vlen][value], big-endian, the same shape the TLV carries
   and the same the datastore holds. Returns the bytes written, or 0 if it does not fit.
   NEITHER BRANCH WRITES A LENGTH OF ITS OWN: `vlen` is the length, for a string and for a
   fixed-width type alike, so the string's second length byte went with the old framing. */
static inline size_t iotdata_node_config_encode_row(const int i, uint8_t *const buf, const size_t size) {
    if (buf && i >= 0 && i < (int)IOTDATA_NODE_CFG_COUNT) {
        const iotdata_node_config_row_t *const row = &iotdata_node_config_table[i];
        if (iotdata_node_config_type_is_sized(row->type)) {
            const uint16_t n = _iotdata_node_config_value[i].s.len;
            if (n > IOTDATA_NODE_CONFIG_STRING_MAX || (size_t)(IOTDATA_NODE_CONFIG_RECORD_HEAD + n) > size)
                return 0;
            buf[0] = (uint8_t)row->id;
            buf[1] = (uint8_t)n;
            if (n > 0 && _iotdata_node_config_value[i].s.p)
                memcpy(&buf[IOTDATA_NODE_CONFIG_RECORD_HEAD], _iotdata_node_config_value[i].s.p, n);
            return (size_t)(IOTDATA_NODE_CONFIG_RECORD_HEAD + n);
        }
        const uint8_t w = iotdata_node_config_type_size(row->type);
        if (w == 0 || (size_t)(IOTDATA_NODE_CONFIG_RECORD_HEAD + w) > size)
            return 0; /* a type with no width: nothing sensible to write (BLOB is still refused) */
        buf[0] = (uint8_t)row->id;
        buf[1] = w;
        uint64_t raw = iotdata_node_config_type_is_signed(row->type) ? (uint64_t)_iotdata_node_config_value[i].i : _iotdata_node_config_value[i].u;
        if (row->type == IOTDATA_NODE_CONFIG_TYPE_FLOAT) {
            uint32_t bits;
            memcpy(&bits, &_iotdata_node_config_value[i].f, sizeof(bits));
            raw = bits;
        }
        for (uint8_t b = 0; b < w; b++)
            buf[IOTDATA_NODE_CONFIG_RECORD_HEAD + b] = (uint8_t)(raw >> (8u * (w - 1u - b)));
        return (size_t)(IOTDATA_NODE_CONFIG_RECORD_HEAD + w);
    }
    return 0;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* A SELECTION OF ROWS, BY ID, which CONFIG takes like every other subject -- and now BY THE SAME
   MECHANISM, because a row id is a kvr KEY (2026-12-06). The unit was twelve bits in two bytes and
   needed iotdata_node_select_has_id16() all to itself; it is one byte and reads through
   iotdata_node_select_has_key(), so that function is deleted and a rule's key window addresses
   config rows like any other subject's keys. An EMPTY selection is every row, which is what a
   CONFIG request has always meant and what every rule still sends.
 *
 * THE TOTAL IS STILL THE WHOLE TABLE'S, not the selection's: `total` is a COMPLETENESS marker for
   a split answer, so a reader can tell "this is all of it" from "there is more coming". A narrowed
   request that reported its own narrowed total would say a node has three config rows. */
static inline int iotdata_node_config_encode(uint8_t *const buf, const size_t size, iotdata_node_partial_t *const p, const uint8_t *const sel, const size_t sellen) {
    size_t at = 0;
    if (buf) {
        uint8_t packed = 0;
        bool more = false;
        uint32_t cur = p ? p->cursor : 0u;
        for (; cur < (uint32_t)IOTDATA_NODE_CFG_COUNT; cur++) {
            if (iotdata_node_select_has_key(sel, sellen, (uint8_t)iotdata_node_config_table[cur].id)) {
                const size_t n = iotdata_node_config_encode_row((int)cur, buf + at, size - at);
                if (n > 0) {
                    at += n;
                    packed++;
                } else {
                    if (at > 0) {
                        more = true; /* no room left in THIS chunk: the next frame resumes here */
                        break;
                    }
                }
            }
        }
        if (p) {
            p->total = (uint8_t)IOTDATA_NODE_CFG_COUNT;
            p->chunk = packed;
            p->more = more;
            p->cursor = more ? cur : 0u; /* 0: the table is done, a later request restarts it */
        }
    }
    return (int)at;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHAT THIS SCOPE ANSWERS, STATED SO NOBODY READS IT AS SOMETHING BETTER (I.25, decided
 * 2026-12-08). It is **the last over-the-air write's echo**: which rows that one frame actually
 * moved. That is all it is, and three consequences follow that its name does not suggest --
 *
 *   - a LOCAL write is never in it. A row set at the console is as written as a row can be.
 *   - it does not survive a reboot: a plain static array, not part of the image.
 *   - the next write REPLACES it. A record of one event, never a history.
 *
 * SO IT IS AN INTERNAL DETAIL OF THE WRITE PATH, and the only party its answer can inform is the
 * manager that just sent the write -- which already knows what it sent. Do not build a reader on
 * it, and do not present it to an operator as "what has been configured on this node".
 *
 * THE QUESTION AN OPERATOR ACTUALLY ASKS -- *"what was chosen here, as against what this firmware
 * would have defaulted to?"* -- IS NOT ANSWERED ANYWHERE YET, deliberately. A chosen-flag, one bit
 * per row in the image, is the right answer: it records the DECISION, survives a reboot and
 * survives a firmware change. It is sequenced with the SETTINGS lift because that already needs an
 * image format change, and doing it alone would cost every node a reseed for one feature.
 *
 * AND NOT differs-from-default, WHICH IS THE TRAP. The store is DENSE -- save() writes every row
 * and load() applies defaults then overwrites them -- so a saved value is always present and
 * "differs from default" compares it against the CURRENT build's default. Change a default and
 * every untouched row carrying the old one starts reporting as deliberately chosen. It would be
 * nearly free and actively misleading, which is worse than absent. */
static bool _iotdata_node_config_written[IOTDATA_NODE_CFG_COUNT];

/* THE WRITTEN SCOPE IS MARKED FROM THE COMMITTED SET, NEVER DURING THE WALK. Fixed 2026-12-07
   (I.25); it used to set the flag next to the stage call, one record at a time, and that was wrong
   for a reason the staging API makes plain: a remote write is ALL-OR-NOTHING -- one bad value sets
   `u.rejected` and commit changes nothing -- so marking as we go named every row of a frame that
   was then refused in its entirety. `conf written` answered with rows whose values had not moved,
   which is the one thing a scope must never do, whatever the scope is later decided to mean.

   `u.touched[]` IS THE HONEST SET AND IT IS ALREADY COMPUTED. Commit narrows it from "the update
   named it" to "and it actually moved" -- it has to, because the notify loop beside it must not
   announce a value that did not change, and for a string it is the only point where the comparison
   is still possible. So the answer is a copy, not a second walk of the frame, and it comes out
   strictly better than the old one: a row written with the value it already held is NAMED by the
   frame and is not WRITTEN by it, and now says so.

   A REFUSED WRITE LEAVES THE SCOPE EMPTY rather than leaving the previous answer standing. The
   scope describes the most recent apply and nothing else; "the last write wrote nothing" is true
   and simple, where a stale answer from an earlier write would be a fresh way of naming rows this
   write did not touch. It also puts a wholly-refused write and an accepted-but-changed-nothing
   write on the same footing, which is what an operator reading the two cases would expect.

   This does NOT settle what the scope should BE -- see I.25, where the useful question is "what has
   been chosen here, as against what this firmware would have defaulted to", which needs a flag in
   the image. This only stops the present answer being false. */
static inline bool iotdata_node_config_apply(const uint8_t *const buf, const size_t len, datastore_t *const ds, bool *const reboot_out) {
    iotdata_node_config_update_t u;
    iotdata_node_config_update_begin(&u, true);
    memset(_iotdata_node_config_written, 0, sizeof(_iotdata_node_config_written));
    for (size_t at = 0; at < len;) {
        uint16_t id = 0;
        int i = -1;
        iotdata_node_config_value_t v;
        const size_t n = iotdata_node_config_record_read(buf + at, len - at, &id, &i, &v);
        if (n == 0)
            break;
        if (i >= 0)
            (void)iotdata_node_config_update_stage(&u, id, &v); /* a rejection poisons the whole update */
        at += n;
    }
    if (!iotdata_node_config_update_commit(&u, ds, reboot_out))
        return false; /* nothing moved, so nothing is written: the memset above is the whole answer */
    for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++)
        _iotdata_node_config_written[i] = u.touched[i];
    return true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_config_encode_written(uint8_t *const buf, const size_t size) {
    size_t at = 0;
    for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++)
        if (_iotdata_node_config_written[i]) {
            const size_t n = iotdata_node_config_encode_row(i, buf + at, size - at);
            if (n == 0)
                break; /* cannot happen for a write that itself fitted one frame, but never overrun */
            at += n;
        }
    return (int)at;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static uint8_t _iotdata_node_config_buffer[IOTDATA_NODE_CONFIG_IMAGE_MAX]; // XXX

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_config_save(datastore_t *const ds) {
    if (ds) {
        _iotdata_node_config_buffer[0] = IOTDATA_NODE_CONFIG_IMAGE_MAGIC;
        size_t at = 1;
        for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++)
            at += iotdata_node_config_encode_row(i, _iotdata_node_config_buffer + at, sizeof(_iotdata_node_config_buffer) - at);
        return datastore_write(ds, IOTDATA_NODE_CONFIG_STORE_KEY, _iotdata_node_config_buffer, at);
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* Returns whether an image was READ AND APPLIED. An image of another format is not one: the defaults
   above stand and false says so, which is the same answer as no image at all -- because to this
   node's configuration it is the same situation. */
static inline bool iotdata_node_config_load(datastore_t *const ds) {
    iotdata_node_config_defaults(); // defaults first
    if (ds) {
        size_t len = 0;
        if (datastore_read(ds, IOTDATA_NODE_CONFIG_STORE_KEY, _iotdata_node_config_buffer, sizeof(_iotdata_node_config_buffer), &len)) {
            if (len < 1u || _iotdata_node_config_buffer[0] != IOTDATA_NODE_CONFIG_IMAGE_MAGIC)
                return false; /* another format: every row keeps the default it already has */
            for (size_t at = 1; at < len;) {
                const size_t n = iotdata_node_config_decode_row(_iotdata_node_config_buffer + at, len - at);
                if (n == 0)
                    break;
                at += n;
            }
            return true;
        }
    }
    return false;
}
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE CONSOLE IS NOT HERE ANY MORE. `conf` moved to iotdata_node_console_config.h on 2026-12-02,
// for the reason that file states: inside this expansion its existence depended on whether the
// console header had been included before the pass, which nothing enforced and nothing reported.
// An application that wants the verb includes that file AFTER its own include of this one.
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_ENTRIES && !IOTDATA_NODE_CONFIG_EXPANDED */
