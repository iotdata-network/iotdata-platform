// Config: the table is compiled in, the accessors are type-checked, a write is all-or-nothing.

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h> /* the config table's text parser: strtof, strtoll */
#include <string.h>

#include "iotdata.h"
#include "iotdata_node.h"
#include "iotdata_node_partial.h"

#include "device/d_format.h" /* snprintf_inline, which the config formatter returns through */
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_config.h" /* the types, so the handler below can be written */

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* A handler that acts, and one that rejects across two entries at once. */
static int g_notified = 0;
static bool on_channel(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *old, const iotdata_node_config_info_t *info) {
    (void)row;
    (void)old;
    (void)info;
    g_notified++;
    return false;
}

/* Cross-entry: the floor must not exceed the ceiling, which can only be judged once both proposed
   values are in hand. This is the whole reason a write is staged before it is applied. */
static bool tx_min_le_max(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u);
static bool tx_max_ge_min(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u);

#define IOTDATA_NODE_CONFIG_ENTRIES(X) \
    /*  NAME            id     TYPE   min    max     default  flags                       validate     notify        help */ \
    X(TX_PERIOD_S, 0x001, U16, 10, 3600, 60, 0, NULL, NULL, "how often a reading goes out") \
    X(LORA_CHANNEL, 0x002, U8, 0, 83, 23, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, on_channel, "the radio channel") \
    X(TRIM_MV, 0x003, I16, -500, 500, 0, 0, NULL, NULL, "a signed calibration offset") \
    X(SERIAL_NO, 0x004, U32, 0, 0xFFFFFFFF, 7, IOTDATA_NODE_CONFIG_FLAG_READONLY, NULL, NULL, "the unit's serial number, which is a fact and not a setting") \
    X(DEBUG_MS, 0x007, U16, 1, 60000, 500, IOTDATA_NODE_CONFIG_FLAG_LOCAL, NULL, NULL, "how often the debug line prints") \
    X(TX_MIN_S, 0x005, U16, 1, 3600, 20, 0, tx_min_le_max, NULL, "the shortest gap between transmissions") \
    X(TX_MAX_S, 0x006, U16, 1, 3600, 40, 0, tx_max_ge_min, NULL, "the longest")

#include "iotdata_node_config.h"

static bool tx_min_le_max(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u) {
    iotdata_node_config_value_t mx;
    if (v->u < row->min.u || v->u > row->max.u)
        return false;
    return iotdata_node_config_update_peek(u, IOTDATA_NODE_CFG_TX_MAX_S, &mx) && v->u <= mx.u;
}
static bool tx_max_ge_min(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u) {
    iotdata_node_config_value_t mn;
    if (v->u < row->min.u || v->u > row->max.u)
        return false;
    return iotdata_node_config_update_peek(u, IOTDATA_NODE_CFG_TX_MIN_S, &mn) && v->u >= mn.u;
}

int main(void) {
    printf("iotdata_node_config: a compiled-in table, checked at build time\n\n");

    printf("defaults, and reading them back\n");
    /* BEFORE anything has run: the table is already at its defaults, not at zero. An init path
       ordered ahead of the load then reads a plausible value instead of a zero it would act on. */
    CHECK(iotdata_node_config_u16(TX_PERIOD_S) == 60 && iotdata_node_config_u8(LORA_CHANNEL) == 23, "a read before any init sees the defaults, not zero");
    iotdata_node_config_defaults();
    CHECK(iotdata_node_config_u16(TX_PERIOD_S) == 60, "a default is the table's");
    CHECK(iotdata_node_config_u8(LORA_CHANNEL) == 23, "for every row");
    CHECK(iotdata_node_config_i16(TRIM_MV) == 0, "signed included");
    /* iotdata_node_config_u16(LORA_CHANNEL) would not COMPILE: the id carries its type as a sibling */
    CHECK(IOTDATA_NODE_CFG_LORA_CHANNEL__TYPE == IOTDATA_NODE_CONFIG_TYPE_U8, "the type sibling is what an accessor asserts on");

    printf("a write is all-or-nothing\n");
    iotdata_node_config_update_t u;
    iotdata_node_config_update_begin(&u, false);
    CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_TX_PERIOD_S, &(iotdata_node_config_value_t){ .u = 120 }), "in bounds");
    CHECK(!iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_LORA_CHANNEL, &(iotdata_node_config_value_t){ .u = 200 }), "out of bounds is refused");
    bool reboot = false;
    CHECK(!iotdata_node_config_update_commit(&u, NULL, &reboot), "and the whole update with it");
    CHECK(iotdata_node_config_u16(TX_PERIOD_S) == 60, "so the GOOD value did not take either: half-applied is worse than none");

    printf("a good one commits, and only what changed is announced\n");
    g_notified = 0;
    iotdata_node_config_update_begin(&u, false);
    CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_TX_PERIOD_S, &(iotdata_node_config_value_t){ .u = 120 }), "staged");
    CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_LORA_CHANNEL, &(iotdata_node_config_value_t){ .u = 23 }), "staged, but unchanged");
    CHECK(iotdata_node_config_update_commit(&u, NULL, &reboot), "committed");
    CHECK(iotdata_node_config_u16(TX_PERIOD_S) == 120, "the new value is live");
    CHECK(g_notified == 0, "and a value written to what it already was announces nothing");
    CHECK(!reboot, "nor asks for a reboot it does not need");

    printf("a changed value announces, and the reboot flag is the table's to insist on\n");
    iotdata_node_config_update_begin(&u, false);
    CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_LORA_CHANNEL, &(iotdata_node_config_value_t){ .u = 42 }), "staged");
    CHECK(iotdata_node_config_update_commit(&u, NULL, &reboot), "committed");
    CHECK(g_notified == 1, "the handler was told, once");
    CHECK(reboot, "and the row's flag asked for a restart even though the handler did not");

    printf("read-only is reportable, not writable\n");
    iotdata_node_config_update_begin(&u, false);
    CHECK(!iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_SERIAL_NO, &(iotdata_node_config_value_t){ .u = 9 }), "refused");
    CHECK(iotdata_node_config_u32(SERIAL_NO) == 7, "and unchanged");

    printf("a pair that must agree is judged together, which is why staging exists\n");
    iotdata_node_config_update_begin(&u, false);
    /* each alone is in bounds; together they are nonsense, and only the SET can see that */
    CHECK(!iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_TX_MIN_S, &(iotdata_node_config_value_t){ .u = 100 }), "a floor of 100 against a ceiling of 40 is refused");
    CHECK(u.rejected, "and the whole update is poisoned, not just that entry");
    iotdata_node_config_update_begin(&u, false);
    CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_TX_MAX_S, &(iotdata_node_config_value_t){ .u = 200 }), "raise the ceiling first");
    CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_TX_MIN_S, &(iotdata_node_config_value_t){ .u = 100 }), "and the floor now fits, because the peek sees the STAGED ceiling");
    CHECK(iotdata_node_config_update_commit(&u, NULL, &reboot), "committed together");
    CHECK(iotdata_node_config_u16(TX_MIN_S) == 100 && iotdata_node_config_u16(TX_MAX_S) == 200, "both live");

    printf("the image is self-describing, and survives the table changing under it\n");
    datastore_t ds;
    CHECK(datastore_open(&ds, "/tmp/iotdata-cfg-test"), "store opened");
    CHECK(iotdata_node_config_save(&ds), "saved");
    iotdata_node_config_defaults();
    CHECK(iotdata_node_config_u16(TX_PERIOD_S) == 60, "back to defaults");
    CHECK(iotdata_node_config_load(&ds), "loaded");
    CHECK(iotdata_node_config_u16(TX_PERIOD_S) == 120, "and the written values came back");
    CHECK(iotdata_node_config_u8(LORA_CHANNEL) == 42, "all of them");

    /* a record for an id this build does not have is SKIPPED, and everything after it still reads:
       that is what lets a firmware change drop a config without wiping the rest */
    uint8_t img[32];
    size_t at = 0;
    /* the record is a kvr entry now: [key][vlen][type][value], and the key is one byte */
    img[at++] = 0x7Fu; /* a row id this build does not have */
    img[at++] = 3u;    /* vlen: the type byte and two of value */
    img[at++] = IOTDATA_NODE_CONFIG_TYPE_U16;
    img[at++] = 0x00;
    img[at++] = 0x05;
    at += iotdata_node_config_encode_row(IOTDATA_NODE_CFG_IX_TRIM_MV, img + at, sizeof(img) - at);
    iotdata_node_config_defaults();
    for (size_t i = 0; i < at;) {
        const size_t n = iotdata_node_config_decode_row(img + i, at - i);
        if (n == 0)
            break;
        i += n;
    }
    CHECK(iotdata_node_config_i16(TRIM_MV) == 0, "a retired id is skipped");

    /* sign extension: a negative i16 must come back negative, not as 65036 */
    iotdata_node_config_update_begin(&u, false);
    CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_TRIM_MV, &(iotdata_node_config_value_t){ .i = -500 }), "staged");
    CHECK(iotdata_node_config_update_commit(&u, &ds, NULL), "committed");
    iotdata_node_config_defaults();
    CHECK(iotdata_node_config_load(&ds), "loaded");
    CHECK(iotdata_node_config_i16(TRIM_MV) == -500, "a negative value survives the round trip");

    printf("\nFLAG_LOCAL: settable where a person is, refused off the air\n");
    iotdata_node_config_defaults();
    { /* locally: an ordinary write */
        iotdata_node_config_update_t lu;
        iotdata_node_config_update_begin(&lu, false);
        CHECK(iotdata_node_config_update_stage(&lu, IOTDATA_NODE_CFG_DEBUG_MS, &(iotdata_node_config_value_t){ .u = 2000 }), "console, file, command line: yes");
        CHECK(iotdata_node_config_update_commit(&lu, &ds, NULL), "committed");
        CHECK(iotdata_node_config_u16(DEBUG_MS) == 2000, "and took");
    }
    { /* the same id, the same value, off the radio */
        iotdata_node_config_update_t ru;
        iotdata_node_config_update_begin(&ru, true);
        CHECK(!iotdata_node_config_update_stage(&ru, IOTDATA_NODE_CFG_DEBUG_MS, &(iotdata_node_config_value_t){ .u = 3000 }), "over the air: no");
        CHECK(!iotdata_node_config_update_commit(&ru, &ds, NULL), "and it poisons the update, like any refusal");
        CHECK(iotdata_node_config_u16(DEBUG_MS) == 2000, "nothing moved");
    }
    { /* a remote batch containing one: all or nothing still holds */
        iotdata_node_config_update_t ru;
        iotdata_node_config_update_begin(&ru, true);
        (void)iotdata_node_config_update_stage(&ru, IOTDATA_NODE_CFG_TX_PERIOD_S, &(iotdata_node_config_value_t){ .u = 90 });
        (void)iotdata_node_config_update_stage(&ru, IOTDATA_NODE_CFG_DEBUG_MS, &(iotdata_node_config_value_t){ .u = 3000 });
        CHECK(!iotdata_node_config_update_commit(&ru, &ds, NULL), "one local row refuses the whole remote batch");
        CHECK(iotdata_node_config_u16(TX_PERIOD_S) != 90, "so the writable one did not take either");
    }
    /* and it is still REPORTED: a manager that cannot read it cannot say what the node is doing */
    {
        uint8_t wire[IOTDATA_NODE_CONFIG_IMAGE_MAX];
        iotdata_node_partial_t p = { 0 };
        const int n = iotdata_node_config_encode(wire, sizeof(wire), &p, NULL, 0);
        CHECK(n > 0 && p.chunk == IOTDATA_NODE_CFG_COUNT, "every row is in the report, local ones included");
    }

    printf("\na record read without the table: all a gateway has of another node's rows\n");
    {
        /* [key][vlen][value ...] -- a plain kvr, and the type is NOT on the wire */
        const uint8_t rec[] = {
            0x7E, 0x04, 0x00, 0x00, 0x01, 0xF4, /* 0x7E, four bytes: no such row in this build */
            0x7D, 0x01, 0xFB,                   /* 0x7D, one byte */
            0x7C, 0x02, 'h',  'i',              /* 0x7C, two bytes */
        };
        uint16_t id = 0;
        const uint8_t *raw = NULL;
        uint8_t vlen = 0;
        int i = 0;
        iotdata_node_config_value_t v;
        /* PEEK IS FRAMING ONLY, because without the table there is nothing else to be had: an id and
           its bytes. That is exactly what a gateway holding another node's rows can report. */
        CHECK(iotdata_node_config_record_peek(rec, sizeof(rec), &id, &raw, &vlen) == 6 && id == 0x7E && vlen == 4 && raw == rec + 2, "a row this build does not have still yields its id and its bytes");
        CHECK(iotdata_node_config_record_read(rec, sizeof(rec), &id, &i, &v) == 6 && i == -1, "where record_read skips it, by the same length");
        CHECK(iotdata_node_config_record_peek(rec + 6, 3, &id, &raw, &vlen) == 3 && id == 0x7D && vlen == 1, "and the next record is found, because vlen said where it starts");
        CHECK(iotdata_node_config_record_peek(rec + 9, 4, &id, &raw, &vlen) == 4 && vlen == 2 && memcmp(raw, "hi", 2) == 0, "a string's bytes by vlen -- it carries no length of its own any more");
        CHECK(iotdata_node_config_record_peek(rec, 5, &id, &raw, &vlen) == 0, "and a truncated record is not read at all");
        /* THE TABLE IS THE AUTHORITY ON TYPE, so decoding is a separate question from framing, and a
           WIDTH that disagrees with the row's type is refused rather than guessed at. */
        CHECK(iotdata_node_config_value_decode(IOTDATA_NODE_CONFIG_TYPE_I8, rec + 8, 1, &v) && v.i == -5, "signed, sign-extended, read as the table says");
        CHECK(!iotdata_node_config_value_decode(IOTDATA_NODE_CONFIG_TYPE_U16, rec + 2, 4, &v), "a u16 arriving in four bytes is not a u16, and is not guessed at");
        /* A BLOB HAS NO WIDTH AND THAT IS NOW THE POINT, not a reason to refuse it: its length is
           its own, exactly as a string's is, so any length the record's vlen can state decodes.
           This assertion read the other way until 2026-12-07 -- BLOB was defined and refused for
           want of a caller, and the SETTINGS lift is the caller (I.17). */
        CHECK(iotdata_node_config_value_decode(IOTDATA_NODE_CONFIG_TYPE_BLOB, rec + 2, 4, &v) && v.s.len == 4 && (const uint8_t *)v.s.p == rec + 2, "a blob decodes at whatever length it arrived in, borrowing the frame's own bytes");
        CHECK(iotdata_node_config_value_decode(IOTDATA_NODE_CONFIG_TYPE_BLOB, rec + 2, 0, &v) && v.s.len == 0, "including empty, which is how a list says it has no rows");
        CHECK(!iotdata_node_config_value_decode(IOTDATA_NODE_CONFIG_TYPE_BLOB, rec + 2, (size_t)IOTDATA_NODE_CONFIG_STRING_MAX + 1u, &v), "and above what a vlen can state, it is refused");
        /* AND ITS TEXT FORM IS HEX, which round-trips and is honest -- where a nicer grammar is the
           business of whichever row knows what the records mean. Reading is complete; WRITING from
           text is not implemented yet, and says so rather than half-doing it. */
        {
            const iotdata_node_config_row_t blob_row = { .type = IOTDATA_NODE_CONFIG_TYPE_BLOB };
            const iotdata_node_config_value_t bv = { .s = { (const char *)"\x03\x05\x37", 3u } };
            char hb[16];
            CHECK(strcmp(_iotdata_node_config_fmt(&blob_row, &bv, hb, sizeof(hb)), "030537") == 0, "a blob renders as hex");
            CHECK(strcmp(_iotdata_node_config_fmt(&blob_row, &bv, hb, 5), "03..") == 0, "and a clamped one is MARKED, because a cut hex dump is a different value");
            /* SETTING ONE FROM TEXT IS TESTED IN test_node_config_string.c, which is the suite that
               has a real BLOB row -- and therefore a real arena, since the arena is sized by the
               rows the build actually declares. This build has no sized rows at all, so there is
               nowhere to decode into, and that is the correct answer rather than a limitation. */
            iotdata_node_config_value_t pv;
            CHECK(!_iotdata_node_config_parse_into(&blob_row, "030537", &pv, NULL), "with no transaction there is nowhere to decode into, and that is refused rather than mishandled");
        }
    }

    /* --- THE WRITTEN SCOPE, which had no unit test and no caller until 2026-12-07 -------------
       AND WHAT IT ACTUALLY MEANS IS NOT WHAT ITS NAME SUGGESTS, which is why writing this test was
       worth more than the checks in it. `written` is CLEARED AT THE START OF EVERY `apply` and set
       from the COMMITTED set when that apply succeeds, so the scope answers:

           "which rows did the most recent OVER-THE-AIR write actually change?"

       and NOT "which rows differ from their defaults", nor "which rows has anybody ever changed".
       Four things follow, and each is asserted below:
         - a LOCAL write (console, or C through update_begin/stage/commit) never appears here at all;
         - the answer does not survive a reboot, being a plain static array;
         - the next write REPLACES it rather than adding to it;
         - and a row the frame NAMED but did not MOVE -- including every row of a frame that was
           refused as a whole -- is not in it.
       WHICH IS WHY NOTHING CALLS IT (doc/node.md 1.5 noted the absence without the reason): the
       only party the answer can inform is the manager that just sent the write, and that manager
       already knows what it sent. See I.25 -- the scope an operator actually wants is "what has
       been chosen here", which needs a flag in the IMAGE and is a decision, not a patch.

       THE LAST OF THE FOUR WAS A DEFECT UNTIL 2026-12-07 and is the reason this group grew: the
       flag was set beside the `stage` call as the frame was walked, before the commit that decides
       whether any of it happens. A remote write is all-or-nothing, so one bad value refused the lot
       and left every row of that frame marked written. Those two assertions are at the end. */
    printf("\nthe WRITTEN scope: the rows the last over-the-air write actually changed\n");
    {
        uint8_t w[IOTDATA_NODE_CONFIG_IMAGE_MAX];
        iotdata_node_config_defaults();

        /* A LOCAL WRITE IS NOT IN IT, which is the first surprise and a real limitation: a row set
           at the console is as written as any, and this scope cannot see it. */
        iotdata_node_config_update_t wu;
        iotdata_node_config_update_begin(&wu, false);
        (void)iotdata_node_config_update_stage(&wu, IOTDATA_NODE_CFG_TX_PERIOD_S, &(iotdata_node_config_value_t){ .u = 120 });
        bool rb = false;
        CHECK(iotdata_node_config_update_commit(&wu, &ds, &rb), "a local write commits");
        CHECK(iotdata_node_config_u16(TX_PERIOD_S) == 120, "and took");
        CHECK(iotdata_node_config_encode_written(w, sizeof(w)) == 0, "and is NOT in the written scope: only an over-the-air apply records one");

        /* AN OVER-THE-AIR WRITE IS. Hand-built, because that is the only path that records. */
        uint8_t rec[8];
        rec[0] = (uint8_t)IOTDATA_NODE_CFG_TX_PERIOD_S;
        rec[1] = 2u;
        rec[2] = 0u;
        rec[3] = 90u; /* 90, big-endian in two bytes */
        CHECK(iotdata_node_config_apply(rec, 4u, &ds, &rb), "an over-the-air write is accepted");
        const int n = iotdata_node_config_encode_written(w, sizeof(w));
        CHECK(n > 0, "and IS in the written scope");

        /* IDENTIFIED BY DECODING, not by eyeballing w[0]: a record is [key][vlen][value] and an
           assertion on the first byte passes for any encoding that starts with the same number. */
        uint16_t id = 0;
        int idx = -1;
        iotdata_node_config_value_t v;
        const size_t used = iotdata_node_config_record_read(w, (size_t)n, &id, &idx, &v);
        CHECK(used > 0 && id == (uint16_t)IOTDATA_NODE_CFG_TX_PERIOD_S, "naming the row the write named");
        CHECK(v.u == 90, "and carrying what it now holds");
        /* AND THE ANSWER IS THAT ROW ALONE. This is the assertion that fails if the scope silently
           degrades into `all`, which is the only way it can break with nothing looking wrong. */
        CHECK(used == (size_t)n, "and it alone: a scope that returns everything is not a scope");

        /* THE NEXT WRITE REPLACES THE ANSWER, it does not accumulate -- so the scope is a record of
           one event and never a history. A write naming a DIFFERENT row must leave the first out. */
        rec[0] = (uint8_t)IOTDATA_NODE_CFG_LORA_CHANNEL;
        rec[1] = 1u;
        rec[2] = 20u;
        CHECK(iotdata_node_config_apply(rec, 3u, &ds, &rb), "a second write, naming another row");
        const int n2 = iotdata_node_config_encode_written(w, sizeof(w));
        uint16_t id2 = 0;
        int idx2 = -1;
        const size_t used2 = iotdata_node_config_record_read(w, (size_t)n2, &id2, &idx2, &v);
        CHECK(used2 > 0 && id2 == (uint16_t)IOTDATA_NODE_CFG_LORA_CHANNEL, "the answer is the SECOND write's row");
        CHECK(used2 == (size_t)n2, "and only it: the previous write is gone, because this is one event and not a history");

        /* AN UNKNOWN ID IS NOT RECORDED, which matters because `apply` skips it rather than failing:
           a row this build does not have must not appear in an answer about this build's rows. */
        rec[0] = 0x7Fu; /* nothing has this */
        rec[1] = 1u;
        rec[2] = 1u;
        CHECK(iotdata_node_config_apply(rec, 3u, &ds, &rb), "a write naming only an unknown row is accepted (it is skipped, not fatal)");
        CHECK(iotdata_node_config_encode_written(w, sizeof(w)) == 0, "and records NOTHING: an id this build lacks is not one of its written rows");

        /* AND IT NEVER OVERRUNS: a buffer too small for the record yields nothing rather than half
           of one, because half a record is indistinguishable from a whole one to a reader. */
        rec[0] = (uint8_t)IOTDATA_NODE_CFG_LORA_CHANNEL;
        rec[1] = 1u;
        rec[2] = 21u;
        CHECK(iotdata_node_config_apply(rec, 3u, &ds, &rb), "one more write, to have something to encode");
        CHECK(iotdata_node_config_encode_written(w, 2) == 0, "a buffer that cannot hold the record yields nothing, not a fragment");

        /* NAMED IS NOT WRITTEN. The row above now holds 21; naming it again with 21 is a frame that
           is accepted, changes nothing, and must therefore record nothing. This is the behaviour
           that falls out of marking from the committed set -- the old code marked on sight and
           could not tell the two apart -- and it is the cheap half of the assertion below. */
        CHECK(iotdata_node_config_u8(LORA_CHANNEL) == 21, "the row holds what the last write left");
        rec[0] = (uint8_t)IOTDATA_NODE_CFG_LORA_CHANNEL;
        rec[1] = 1u;
        rec[2] = 21u; /* the value it already holds */
        CHECK(iotdata_node_config_apply(rec, 3u, &ds, &rb), "a write naming a row with the value it ALREADY holds is accepted");
        CHECK(iotdata_node_config_encode_written(w, sizeof(w)) == 0, "and records NOTHING: a row the frame named but did not move was not written by it");

        /* AND THE DEFECT ITSELF (I.25, fixed 2026-12-07): A WHOLLY REFUSED WRITE RECORDS NOTHING.
           A remote write is all-or-nothing, so a frame carrying one bad value changes no row at
           all -- and the old code, marking beside the `stage` call as it walked, had already named
           every row in it. `conf written` then answered with rows whose values had not moved, which
           is wrong under every option I.25 leaves open for what the scope should mean.

           THE SCOPE IS LOADED FIRST, deliberately: an empty answer proves nothing against a scope
           that was already empty, so the assertion needs a non-empty starting point to be about
           this write at all (doc/node.md rule 22 -- every absence assertion owes a positive one). */
        rec[0] = (uint8_t)IOTDATA_NODE_CFG_LORA_CHANNEL;
        rec[1] = 1u;
        rec[2] = 22u;
        CHECK(iotdata_node_config_apply(rec, 3u, &ds, &rb), "a good write, to put something in the scope");
        CHECK(iotdata_node_config_encode_written(w, sizeof(w)) > 0, "the scope is NOT empty going in, so what follows is this write's doing");

        const uint16_t was_period = iotdata_node_config_u16(TX_PERIOD_S);
        uint8_t bad[8];
        bad[0] = (uint8_t)IOTDATA_NODE_CFG_TX_PERIOD_S; /* a good row ... */
        bad[1] = 2u;
        bad[2] = 0u;
        bad[3] = 100u;
        bad[4] = (uint8_t)IOTDATA_NODE_CFG_LORA_CHANNEL; /* ... and a bad one, 200 against a max of 83 */
        bad[5] = 1u;
        bad[6] = 200u;
        CHECK(!iotdata_node_config_apply(bad, 7u, &ds, &rb), "a frame carrying one out-of-range value is refused as a whole");
        CHECK(iotdata_node_config_u16(TX_PERIOD_S) == was_period, "so even the GOOD row in it did not take");
        CHECK(iotdata_node_config_u8(LORA_CHANNEL) == 22, "and the bad row certainly did not");
        CHECK(iotdata_node_config_encode_written(w, sizeof(w)) == 0, "and NO row of it is in the written scope: pre-fix this named both of them");
    }

    datastore_close(&ds);
    printf("\n%s\n", fails == 0 ? "all ok" : "FAILED");
    return fails == 0 ? 0 : 1;
}
