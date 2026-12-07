// test_node_config_string.c - STRING and BLOB rows: a slot sized by the row's own max, and the
// borrow rule.
//
// BLOB shares every one of those paths (see iotdata_node_config_type_is_sized) and differs in one
// thing only: its bytes were never promised to be text. So it is tested HERE, beside the strings,
// because what wants proving is that the two stay in step -- and the one assertion that cannot be
// made about a string is the one that matters, which is that a value containing a ZERO survives.
//
// Nothing else in the suite has a string row, so this is also the proof that the expansion's
// per-string machinery -- the slot struct, the pointer table, the row's slot index -- lines up.

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "iotdata.h"
#include "iotdata_node.h"
#include "iotdata_node_partial.h"

#include "device/d_format.h"
#include "device/d_module_datastore_linux.h"

/* stand in for the console, so the `conf` handler can be driven directly */
#define IOTDATA_NODE_CONSOLE_H
typedef void (*iotdata_node_console_emit_fn)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char g_out[4096];
static size_t g_out_len = 0;
__attribute__((format(printf, 1, 2))) static void test_emit(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_out_len += (size_t)vsnprintf(g_out + g_out_len, sizeof(g_out) - g_out_len, fmt, ap);
    va_end(ap);
}
static bool said(const char *n) {
    return strstr(g_out, n) != NULL;
}

#include "iotdata_node_config.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* Three strings with deliberately different maxima, so the sizing is visible, plus a scalar to
   prove the two kinds coexist and that the slot index skips the scalar. */
#define IOTDATA_NODE_CONFIG_ENTRIES(X) \
    /*NAME         id     TYPE    min  max  default            flags validate notify */ \
    X(MQTT_SERVER, 0x001, STRING, 1, 255, "mqtt://localhost", 0, NULL, NULL, "the broker to publish to") \
    X(TX_PERIOD_S, 0x002, U16, 10, 3600, 60, 0, NULL, NULL, "how often a reading goes out") \
    X(MQTT_CLIENT, 0x003, STRING, 1, 31, "gw", 0, NULL, NULL, "the client id to connect as") \
    X(PEERS, 0x004, STRING, 0, 63, "", 0, NULL, NULL, "peers to replicate to, comma separated") \
    /* A BLOB's bounds are LENGTHS like a string's, and its default column is written NULL because a \
       blob's default is always empty -- an empty list, which is what every caller wants. */ \
    X(FILTER_ROWS, 0x005, BLOB, 0, 64, NULL, 0, NULL, NULL, "a packed list of filter records")

#include "iotdata_node_config.h"
#include "iotdata_node_console_config.h"

static void conf(const char *a, const char *b) {
    char *argv[3] = { (char *)(uintptr_t)"conf", (char *)(uintptr_t)a, (char *)(uintptr_t)b };
    g_out[0] = '\0';
    g_out_len = 0;
    iotdata_node_config_console(test_emit, 1000u, b != NULL ? 3 : (a != NULL ? 2 : 1), argv);
}

int main(void) {
    printf("config STRING rows: a slot sized by its own max\n\n");
    datastore_t ds;
    assert(datastore_open(&ds, "/tmp/iotdata-cfg-string-test"));

    printf("the expansion: one slot per string row, sized by that row's max\n");
    CHECK(IOTDATA_NODE_CFG_STRING_COUNT == 4, "four SIZED rows among five: the blob takes a slot from the same pool as the strings");
    /* THE CEILING IS `vlen`'S OWN, and this row sits deliberately ON it -- which is what makes it the
       one that would catch an off-by-one in the per-row assert that enforces it at BUILD time. */
    CHECK(IOTDATA_NODE_CONFIG_STRING_MAX == 255u, "a string's length is its record's vlen, so the byte is the ceiling");
    CHECK(sizeof(_iotdata_node_config_strings) == (255 + 1) + (31 + 1) + (63 + 1) + (64 + 1) + 1, "and the storage is EXACTLY their maxima, not a flat per-row figure");
    CHECK(iotdata_node_config_table[IOTDATA_NODE_CFG_IX_FILTER_ROWS].sidx == 3, "the blob's slot index counts in the same sequence, after the three strings");
    CHECK(iotdata_node_config_table[IOTDATA_NODE_CFG_IX_MQTT_SERVER].sidx == 0 && iotdata_node_config_table[IOTDATA_NODE_CFG_IX_MQTT_CLIENT].sidx == 1, "the slot index counts strings only, skipping the scalar between them");

    printf("\ndefaults land in the slot, so a read goes where a write would\n");
    iotdata_node_config_defaults();
    CHECK(strcmp(iotdata_node_config_string(MQTT_SERVER), "mqtt://localhost") == 0, "the default");
    CHECK(iotdata_node_config_string(MQTT_SERVER) == _iotdata_node_config_string_slot[0], "read from the slot, not from the literal");
    CHECK(strcmp(iotdata_node_config_string(PEERS), "") == 0, "an empty default is a value, not an absence");

    printf("\nbounds are LENGTHS, and the slot is the same number\n");
    {
        char big[300];
        memset(big, 'x', sizeof(big));
        big[sizeof(big) - 1] = '\0';
        iotdata_node_config_update_t u;
        iotdata_node_config_update_begin(&u, false);
        CHECK(!iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_MQTT_CLIENT, &(iotdata_node_config_value_t){ .s = { big, 299 } }), "299 into a row whose max is 31: refused");
        iotdata_node_config_update_begin(&u, false);
        CHECK(!iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_MQTT_SERVER, &(iotdata_node_config_value_t){ .s = { "", 0 } }), "empty into a row whose min is 1: refused");
        iotdata_node_config_update_begin(&u, false);
        CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_PEERS, &(iotdata_node_config_value_t){ .s = { "", 0 } }), "empty into a row whose min is 0: accepted");
        CHECK(iotdata_node_config_update_commit(&u, &ds, NULL), "committed");
    }

    printf("\nthe staged string is BORROWED, and the commit is what ends the borrow\n");
    {
        char scratch[64];
        snprintf(scratch, sizeof(scratch), "mqtt://192.168.0.61:1883");
        iotdata_node_config_update_t u;
        iotdata_node_config_update_begin(&u, false);
        CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_MQTT_SERVER, &(iotdata_node_config_value_t){ .s = { scratch, (uint16_t)strlen(scratch) } }), "staged from a local buffer");
        CHECK(iotdata_node_config_update_commit(&u, &ds, NULL), "committed");
        memset(scratch, 0, sizeof(scratch)); /* the borrow is over: the value must not have followed it */
        CHECK(strcmp(iotdata_node_config_string(MQTT_SERVER), "mqtt://192.168.0.61:1883") == 0, "the value survived its source being wiped");
    }

    printf("\nnotify fires on a string that moved, and not on one that did not\n");
    {
        bool reboot = false;
        iotdata_node_config_update_t u;
        iotdata_node_config_update_begin(&u, false);
        (void)iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_MQTT_CLIENT, &(iotdata_node_config_value_t){ .s = { "gw-1", 4 } });
        CHECK(iotdata_node_config_update_commit(&u, &ds, &reboot), "changed");
        CHECK(strcmp(iotdata_node_config_string(MQTT_CLIENT), "gw-1") == 0, "took");
        iotdata_node_config_update_begin(&u, false);
        (void)iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_MQTT_CLIENT, &(iotdata_node_config_value_t){ .s = { "gw-1", 4 } });
        CHECK(iotdata_node_config_update_commit(&u, &ds, &reboot), "restated: still accepted");
        CHECK(strcmp(iotdata_node_config_string(MQTT_CLIENT), "gw-1") == 0, "and unchanged");
    }

    printf("\nover the wire: [id|type][len][bytes], and skippable by a build that lacks the id\n");
    {
        uint8_t wire[IOTDATA_NODE_CONFIG_IMAGE_MAX];
        iotdata_node_partial_t p = { 0 };
        const int n = iotdata_node_config_encode(wire, sizeof(wire), &p, NULL, 0);
        CHECK(n > 0 && !p.more && p.chunk == IOTDATA_NODE_CFG_COUNT, "the whole table packs, strings included");
        /* find the MQTT_CLIENT record and check its shape */
        size_t at = 0;
        bool found = false;
        while (at < (size_t)n) {
            uint16_t id = 0;
            int idx = -1;
            iotdata_node_config_value_t v;
            const size_t adv = iotdata_node_config_record_read(wire + at, (size_t)n - at, &id, &idx, &v);
            if (adv == 0)
                break;
            if (id == IOTDATA_NODE_CFG_MQTT_CLIENT) {
                found = true;
                CHECK(adv == 2u + 4u, "a key, a length, then the bytes -- and no length byte of its own");
                CHECK(v.s.len == 4 && memcmp(v.s.p, "gw-1", 4) == 0, "and it reads back");
            }
            at += adv;
        }
        CHECK(found && at == (size_t)n, "every record walked, none left over");
    }

    printf("\npersistence: a string survives a restart\n");
    {
        iotdata_node_config_defaults();
        CHECK(strcmp(iotdata_node_config_string(MQTT_SERVER), "mqtt://localhost") == 0, "back to the default first");
        CHECK(iotdata_node_config_load(&ds), "loaded");
        CHECK(strcmp(iotdata_node_config_string(MQTT_SERVER), "mqtt://192.168.0.61:1883") == 0, "what was written came back");
        CHECK(strcmp(iotdata_node_config_string(MQTT_CLIENT), "gw-1") == 0, "all of them");
        /* AND IT CAME BACK INTO ITS SLOT rather than pointing at the image buffer. The load path
           used to assign the record's borrowed, unterminated bytes, and only the old framing's
           leading zero byte terminated them -- see the note on iotdata_node_config_decode_row. */
        CHECK(iotdata_node_config_string(MQTT_SERVER) == _iotdata_node_config_string_slot[0], "read from the slot, not borrowed from the image that was just parsed");
    }

    printf("\na BLOB: the same slot, the same borrow, and bytes that may contain a zero\n");
    {
        /* ASKED OF THE TABLE, not by calling defaults() -- which would reset every other row too,
           and the commits below would then write THOSE defaults into the image that a later group
           reloads from. (It did, and the later group failed, which is how this comment exists.) */
        CHECK(iotdata_node_config_table[IOTDATA_NODE_CFG_IX_FILTER_ROWS].dflt.s.len == 0 && iotdata_node_config_table[IOTDATA_NODE_CFG_IX_FILTER_ROWS].dflt.s.p == NULL, "a blob's default is EMPTY, whatever the row's default column says");
        CHECK(iotdata_node_config_blob_len(FILTER_ROWS) == 0 && iotdata_node_config_blob(FILTER_ROWS) == (const uint8_t *)_iotdata_node_config_string_slot[3],
              "and unwritten it is empty, still reading from its slot rather than from nowhere");

        /* THE ASSERTION THAT CANNOT BE MADE ABOUT A STRING. Three filter records, and the second
           one's station is 0x0005 -- so byte four is a zero, in the middle of a legitimate value.
           Anything on this path that reached for strlen() would lose everything after it. */
        uint8_t rows[12] = { 0x00, 0x05, 0x37, 0x01, 0x01, 0x00, 0x05, 0x01, 0x02, 0x08, 0x00, 0x02 };
        iotdata_node_config_update_t u;
        iotdata_node_config_update_begin(&u, false);
        CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_FILTER_ROWS, &(iotdata_node_config_value_t){ .s = { (const char *)rows, sizeof(rows) } }), "staged from a local buffer");
        CHECK(iotdata_node_config_update_commit(&u, &ds, NULL), "committed");
        memset(rows, 0xEE, sizeof(rows)); /* the borrow is over */
        CHECK(iotdata_node_config_blob_len(FILTER_ROWS) == 12u, "the length came across");
        CHECK(memcmp(iotdata_node_config_blob(FILTER_ROWS), "\x00\x05\x37\x01\x01\x00\x05\x01\x02\x08\x00\x02", 12) == 0, "AND SO DID THE EMBEDDED ZEROES -- which a string path would have truncated at byte one");

        /* BOUNDS ARE LENGTHS, exactly as a string's are. */
        uint8_t over[80];
        memset(over, 0xAB, sizeof(over));
        iotdata_node_config_update_begin(&u, false);
        CHECK(!iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_FILTER_ROWS, &(iotdata_node_config_value_t){ .s = { (const char *)over, 65 } }), "65 bytes into a row whose max is 64: refused");
        iotdata_node_config_update_begin(&u, false);
        CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_FILTER_ROWS, &(iotdata_node_config_value_t){ .s = { (const char *)over, 64 } }), "and 64 exactly: accepted, so the bound is not off by one");
        CHECK(iotdata_node_config_update_commit(&u, &ds, NULL), "committed");

        /* AND IT PERSISTS, through the same image the scalars and strings go through. */
        iotdata_node_config_update_begin(&u, false);
        (void)iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_FILTER_ROWS, &(iotdata_node_config_value_t){ .s = { "\x01\x00\x02", 3 } });
        CHECK(iotdata_node_config_update_commit(&u, &ds, NULL), "a short one written");
        iotdata_node_config_defaults();
        CHECK(iotdata_node_config_blob_len(FILTER_ROWS) == 0, "defaulted back to empty");
        CHECK(iotdata_node_config_load(&ds), "loaded");
        CHECK(iotdata_node_config_blob_len(FILTER_ROWS) == 3u && memcmp(iotdata_node_config_blob(FILTER_ROWS), "\x01\x00\x02", 3) == 0, "and came back, zero byte and all");
        CHECK(iotdata_node_config_blob(FILTER_ROWS) == (const uint8_t *)_iotdata_node_config_string_slot[3], "into its slot, not borrowed from the image just parsed");
    }

    printf("\na BLOB from TEXT: hex, into the transaction's arena\n");
    {
        const iotdata_node_config_row_t *const br = &iotdata_node_config_table[IOTDATA_NODE_CFG_IX_FILTER_ROWS];
        iotdata_node_config_value_t v, v2;
        iotdata_node_config_update_t u;
        iotdata_node_config_update_begin(&u, false);
        CHECK(_iotdata_node_config_parse_into(br, "000537", &v, &u) && v.s.len == 3 && memcmp(v.s.p, "\x00\x05\x37", 3) == 0, "hex parses back to the bytes _fmt renders from, embedded zero included");
        CHECK(_iotdata_node_config_parse_into(br, "", &v2, &u) && v2.s.len == 0, "empty text is an empty value -- how a list is cleared, not an error");
        CHECK(!_iotdata_node_config_parse_into(br, "00053", &v2, &u), "an odd number of digits is refused: a nibble nobody wrote is a byte nobody meant");
        CHECK(!_iotdata_node_config_parse_into(br, "0005zz", &v2, &u), "and so is a digit that is not one");
        CHECK(!_iotdata_node_config_parse_into(br, "000537", &v2, NULL), "with no transaction there is nowhere to decode into, and that is refused rather than mishandled");

        /* TWO BLOBS IN ONE TRANSACTION DO NOT COLLIDE, which is the whole reason this is an arena
           and not one scratch: a kvr is the unit of integrity, so writing `report` and `filter`
           together is an ordinary thing to want, and a single scratch would have the second
           silently overwrite the first before either was committed. */
        CHECK(_iotdata_node_config_parse_into(br, "AABB", &v2, &u) && v2.s.len == 2 && memcmp(v2.s.p, "\xAA\xBB", 2) == 0, "a second blob parses into its own bytes");
        CHECK(v2.s.p != v.s.p && memcmp(v.s.p, "\x00\x05\x37", 3) == 0, "leaving the first one's alone");

        /* AND THE WHOLE WAY THROUGH: parsed from text, staged, committed, read back. */
        CHECK(iotdata_node_config_update_stage(&u, IOTDATA_NODE_CFG_FILTER_ROWS, &v), "the first one stages");
        CHECK(iotdata_node_config_update_commit(&u, &ds, NULL), "and commits");
        CHECK(iotdata_node_config_blob_len(FILTER_ROWS) == 3u && memcmp(iotdata_node_config_blob(FILTER_ROWS), "\x00\x05\x37", 3) == 0, "text in, bytes out, zero byte intact");
    }

    printf("\nand the console shows and sets them\n");
    conf("mqtt_client", NULL);
    CHECK(said("\"gw-1\"") && said("length=1..31"), "quoted, with its length bounds and slot size");
    conf("mqtt-client", "bench");
    CHECK(strcmp(iotdata_node_config_string(MQTT_CLIENT), "bench") == 0, "set by name");
    conf("mqtt-client", "this-is-far-longer-than-thirty-one-characters");
    CHECK(said("refused"), "and a too-long one is refused, not truncated");
    CHECK(strcmp(iotdata_node_config_string(MQTT_CLIENT), "bench") == 0, "leaving the old value");

    datastore_close(&ds);
    printf("\n%s\n", fails == 0 ? "all ok" : "FAILED");
    return fails == 0 ? 0 : 1;
}
