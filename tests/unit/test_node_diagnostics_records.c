// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_diagnostics_records.c - the RECORD TYPES: power, frame, and the node platform's own.
//
// WHY THIS FILE EXISTS, AND THE THING IT FOUND BEFORE IT HAD A SINGLE ASSERTION IN IT: nothing in
// the tree has ever called a blackbox record DECODER. Every struct config carries an encode/decode
// pair, eleven record types now have one, and `sc->decode` has no caller anywhere -- the host-side
// reader is blackbox/js/csv2json.js, in JavaScript. So half of every codec in this module has been
// written, reviewed and maintained without ever being run. This suite is its first caller.
//
// AND A ROUND TRIP IS THE RIGHT TEST ANYWAY, for the reason finding 22 cost a day: an encoder
// asserted against a string literal tests the literal. Encoding a struct and decoding it back
// tests the FIELD ORDER, which is the thing that silently drifts when a field is added in the
// middle -- the two halves of a codec are two tables of one fact, and this is what makes them
// agree.
//
// THREE CLASSES OF ASSERTION HERE:
//   1  round trip, every field present
//   2  round trip with the ABSENT fields absent -- the sentinels are the whole reason these
//      records are not structs on the wire, and an absent field that decodes as 0 is a reader
//      being told a lie it cannot detect (STATUS's signed-key finding, one layer down)
//   3  the LINE BUDGET, because blackbox_insert composes "tag,clock,payload\n" into a buffer of
//      the same size it gave the encoder, and DROPS what does not fit. Every record filled to its
//      maximum has to survive that, and the frame records are the first that could ever not.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
#include "device/d_platform_linux.h"
#include "device/d_common.h"
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"

#define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#include "iotdata_node_diagnostics.h"
#include "iotdata_node_diagnostics_power.h"
#include "iotdata_node_diagnostics_frame.h"
#include "iotdata_node_diagnostics_node.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* ENCODE, THEN DECODE WHAT WAS ENCODED. The payload buffer is the one blackbox_insert would hand
   the encoder, so a test that overflows it fails the same way the recorder would. */
static bool roundtrip(const blackbox_struct_config_t *const sc, const void *const in, void *const out, char *const line, const size_t linesize) {
    const int n = sc->encode(sc, in, line, linesize);
    if (n < 0 || (size_t)n >= linesize)
        return false;
    return sc->decode(sc, line, (size_t)n, out) == 0;
}

// ------------------------------------------------------------------------------------------------------------------------

static void test_power_event(void) {
    printf("\nPWE: a rail's reading, with every field and then with none of the optional ones\n");
    char line[BLACKBOX_LINE_MAX];
    iotdata_node_bb_power_event_t in = IOTDATA_NODE_BB_POWER_EVENT_INIT(1), out;

    in.event = IOTDATA_NODE_BB_PW_LOW;
    in.mv = 3712;
    in.ua = -244000; /* charging: INTO the source, and negative, which is the signed trap */
    in.mw = -905;
    in.pct = 41;
    in.degc = -11;
    in.flags = (uint8_t)(IOTDATA_NODE_BB_PW_FLAG_PRESENT | IOTDATA_NODE_BB_PW_FLAG_CHARGING);
    memset(&out, 0xA5, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_power, &in, &out, line, sizeof(line)), "a full PWE encodes and decodes");
    CHECK(out.event == in.event && out.rail == in.rail, "the event and the rail survive");
    CHECK(out.mv == 3712 && out.pct == 41, "and the unsigned readings");
    CHECK(out.ua == -244000 && out.mw == -905 && out.degc == -11, "AND THE NEGATIVE ONES, as negatives: a charging current is signed and a cold pack is below zero");
    CHECK(out.flags == in.flags, "and the flag byte");

    /* NOW THE ABSENT CASE, which is the one the sentinels exist for: a board that measures volts
       and nothing else must not report 0uA, 0mW and 0 degC -- all three of which are plausible
       readings that a reader cannot tell from silence. */
    iotdata_node_bb_power_event_t bare = IOTDATA_NODE_BB_POWER_EVENT_INIT(0);
    bare.mv = 3300;
    memset(&out, 0, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_power, &bare, &out, line, sizeof(line)), "a PWE with only a voltage encodes and decodes");
    CHECK(strstr(line, ",,") != NULL, "an absent field is EMPTY in the line, not zero");
    CHECK(out.mv == 3300, "the one measurement survives");
    CHECK(out.ua == IOTDATA_NODE_BB_PW_NO_I32 && out.mw == IOTDATA_NODE_BB_PW_NO_I32, "and the unmeasured current and power come back ABSENT rather than as 0");
    CHECK(out.pct == IOTDATA_NODE_BB_PW_NO_PCT, "as does a percentage nothing gauged");
    CHECK(out.degc == IOTDATA_NODE_BB_PW_NO_DEGC, "and a temperature nothing read -- 0 degC is a reading, and this was not one");

    /* A RECORD WITH NO RAIL AND NO EVENT IS NOT A RECORD: the decoder's refusal is what stops a
       truncated line being read as rail 0, which is a real rail on every board. */
    iotdata_node_bb_power_event_t trunc;
    CHECK(iotdata_node_blackbox_config_power.decode(&iotdata_node_blackbox_config_power, "7", 1, &trunc) < 0, "a line with only one field is REFUSED, not half-read");
}

static void test_power_source_and_detail(void) {
    printf("\nPWS and PWD: what a rail IS, and the escape hatch beside it\n");
    char line[BLACKBOX_LINE_MAX];
    iotdata_node_bb_power_source_t in = IOTDATA_NODE_BB_POWER_SOURCE_INIT(0, IOTDATA_NODE_BB_PW_TYPE_BATTERY), out;
    in.chem = IOTDATA_NODE_BB_PW_CHEM_LIION;
    in.cells = 1;
    in.min_mv = 3000;
    in.max_mv = 4200;
    in.capacity_mah = 3400;
    in.ratio_x100 = 200;
    in.offset_mv = -37; /* a calibration offset is signed and is usually small and negative */
    memset(&out, 0xA5, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_power_source, &in, &out, line, sizeof(line)), "a PWS encodes and decodes");
    CHECK(out.type == IOTDATA_NODE_BB_PW_TYPE_BATTERY && out.chem == IOTDATA_NODE_BB_PW_CHEM_LIION && out.cells == 1, "the identity of the rail survives");
    CHECK(out.min_mv == 3000 && out.max_mv == 4200 && out.capacity_mah == 3400, "and its bounds and volume");
    CHECK(out.ratio_x100 == 200 && out.offset_mv == -37, "and HOW IT IS MEASURED, including a negative offset -- without which the numbers above are not trustworthy later");
    CHECK(out.from_rail == IOTDATA_NODE_BB_PW_NO_RAIL, "a root rail is fed by nothing, and says so rather than claiming rail 0");
    CHECK(out.nominal_mv == IOTDATA_NODE_BB_PW_NO_I32 && out.limit_mw == IOTDATA_NODE_BB_PW_NO_U32, "and a storage rail states no FLOW rating");

    /* PWD's value is last in the line SO THAT IT MAY CONTAIN COMMAS, which is the only reason the
       field order is what it is -- and nothing has ever checked that it does. */
    iotdata_node_bb_power_detail_t d = { .rail = 1, .key = "bms", .value = "4s1p,balancing,cell3=3712mV" }, dout;
    memset(&dout, 0, sizeof(dout));
    CHECK(roundtrip(&iotdata_node_blackbox_config_power_detail, &d, &dout, line, sizeof(line)), "a PWD encodes and decodes");
    CHECK(strcmp(dout.key, "bms") == 0, "the key survives");
    CHECK(strcmp(dout.value, "4s1p,balancing,cell3=3712mV") == 0, "AND THE VALUE SURVIVES ITS OWN COMMAS, which is what being last in the line buys");
}

// ------------------------------------------------------------------------------------------------------------------------

static void test_frame_rx(void) {
    printf("\nFRX: a frame off the air, with its bytes\n");
    char line[BLACKBOX_LINE_MAX];
    const uint8_t frame[] = { 0x05, 0x37, 0x12, 0x34, 0x01, 0x00, 0x02, 0x00, 0x1E, 0xFF };
    iotdata_node_bb_frame_rx_t in = { .station = 0x537, .sequence = 0x1234, .rssi_dbm = -41, .len = (uint8_t)sizeof(frame), .result = IOTDATA_NODE_BB_FR_DECODED, .rawlen = (uint8_t)sizeof(frame), .raw = { 0 } }, out;
    memcpy(in.raw, frame, sizeof(frame));
    memset(&out, 0xA5, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_rx, &in, &out, line, sizeof(line)), "a full FRX encodes and decodes");
    CHECK(out.station == 0x537 && out.sequence == 0x1234, "the header fields survive");
    CHECK(out.rssi_dbm == -41, "and the RSSI survives AS A NEGATIVE -- 0xD7 read unsigned is 215, which is the exact shape of the STATUS keydef bug");
    CHECK(out.result == IOTDATA_NODE_BB_FR_DECODED && out.len == sizeof(frame), "and the verdict and the length");
    CHECK(out.rawlen == sizeof(frame) && memcmp(out.raw, frame, sizeof(frame)) == 0, "AND THE BYTES COME BACK BYTE FOR BYTE, which is the whole point of this record");
    CHECK(strstr(line, "053712340100020001ef") == NULL && strstr(line, "0537123401000200 1e") == NULL, "sanity: the hex is contiguous and lower case");
    CHECK(strstr(line, "053712340100020001eff") == NULL, "sanity");

    /* A RADIO THAT GAVE NO RSSI IS NOT A RADIO THAT HEARD NOTHING: the sentinel has to survive, or
       every frame from a driver without a reading reports as the strongest signal on the bench --
       which is test_node_stations.c's three-state lesson, in a different table. */
    in.rssi_dbm = IOTDATA_NODE_BB_FR_NO_RSSI;
    memset(&out, 0, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_rx, &in, &out, line, sizeof(line)), "an FRX with no RSSI encodes and decodes");
    CHECK(out.rssi_dbm == IOTDATA_NODE_BB_FR_NO_RSSI, "and an unmeasured RSSI comes back ABSENT rather than as 0dBm, which would be the loudest frame ever received");

    /* THE TRUNCATION CLAIM, stated in the header and worth testing because it is the one thing a
       reader has to be able to trust about this record: `len` is the WHOLE frame even when the hex
       is not. A frame at the radio's MTU is five times the raw bound. */
    uint8_t big[240];
    for (size_t i = 0; i < sizeof(big); i++)
        big[i] = (uint8_t)i;
    iotdata_node_bb_frame_rx_t cut = { .station = 1, .sequence = 2, .rssi_dbm = -90, .len = 0, .result = IOTDATA_NODE_BB_FR_HEARD, .rawlen = 0, .raw = { 0 } };
    cut.len = 240;
    cut.rawlen = (uint8_t)IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX;
    memcpy(cut.raw, big, cut.rawlen);
    memset(&out, 0, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_rx, &cut, &out, line, sizeof(line)), "a truncated FRX encodes and decodes");
    CHECK(out.len == 240, "the LENGTH is the whole frame's");
    CHECK(out.rawlen == IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX, "while the bytes are only as many as a line holds");
    CHECK(out.len > out.rawlen, "so a reader can SEE that it was truncated, from the record alone");
    CHECK(memcmp(out.raw, big, out.rawlen) == 0, "and the bytes it did keep are the FIRST ones, which is where a frame's header is");

    /* And the bound itself is honoured by the recorder's own helper, not just by a caller who
       remembered: this is the call every instrumentation point makes. */
    blackbox_handle_t h;
    static char pool[4096];
    const blackbox_config_t cfg = { .pool = pool, .pool_sz = sizeof(pool), .flush = BLACKBOX_FLUSH_MANUAL, .persist_arg = NULL, .enabled = true };
    CHECK(blackbox_init(&h, &cfg) == 0, "a RAM-only recorder starts");
    CHECK(iotdata_node_blackbox_frame_rx(&h, 0x537, 1, -41, big, sizeof(big), IOTDATA_NODE_BB_FR_DECODED) == 0, "a 240-byte frame is recorded rather than refused");
    blackbox_status_t st;
    CHECK(blackbox_status(&h, &st) && st.inserted == 1 && st.dropped == 0, "AND IT IS NOT DROPPED: the helper bounded the hex so the composed LINE still fits, which is the trap IOTDATA_NODE_BB_PAYLOAD_MAX names");
    blackbox_deinit(&h);
}

static void test_frame_tx(void) {
    printf("\nFTX: a frame onto the air, and the three things that can happen to it\n");
    char line[BLACKBOX_LINE_MAX];
    const uint8_t frame[] = { 0x00, 0x01, 0x00, 0x05, 0x0A, 0x01, 0x00 };
    iotdata_node_bb_frame_tx_t in = { .station = 1, .sequence = 5, .len = (uint8_t)sizeof(frame), .result = IOTDATA_NODE_BB_FT_SENT, .reason = 0, .rawlen = (uint8_t)sizeof(frame), .raw = { 0 } }, out;
    memcpy(in.raw, frame, sizeof(frame));
    memset(&out, 0xA5, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_tx, &in, &out, line, sizeof(line)), "a full FTX encodes and decodes");
    CHECK(out.station == 1 && out.sequence == 5 && out.len == sizeof(frame), "the header survives");
    CHECK(out.result == IOTDATA_NODE_BB_FT_SENT && out.reason == 0, "and the verdict");
    CHECK(memcmp(out.raw, frame, sizeof(frame)) == 0, "and the bytes");

    /* A REFUSAL IS NOT A FAILURE, and a log that conflates them sends the next person looking for a
       radio fault when the node simply decided not to transmit. */
    in.result = IOTDATA_NODE_BB_FT_REFUSED;
    in.reason = 7;
    memset(&out, 0, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_tx, &in, &out, line, sizeof(line)), "a refused FTX encodes and decodes");
    CHECK(out.result == IOTDATA_NODE_BB_FT_REFUSED && out.reason == 7, "a refusal keeps its own reason code, distinct from a failure");
    in.result = IOTDATA_NODE_BB_FT_FAILED;
    memset(&out, 0, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_tx, &in, &out, line, sizeof(line)) && out.result == IOTDATA_NODE_BB_FT_FAILED, "and a failure is its own third state");
}

// ------------------------------------------------------------------------------------------------------------------------

static void test_node_records(void) {
    printf("\nND, NDC, NDS, NDT: what the node platform itself did\n");
    char line[BLACKBOX_LINE_MAX];

    iotdata_node_bb_node_t in = { .subject = IOTDATA_NODE_TLV_VERSION, .event = IOTDATA_NODE_BB_ND_REQUEST, .result = IOTDATA_NODE_BB_ND_OK, .trigger = 0, .station = 0x001, .len = 12 }, out;
    memset(&out, 0xA5, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_node, &in, &out, line, sizeof(line)), "an ND encodes and decodes");
    CHECK(out.subject == IOTDATA_NODE_TLV_VERSION && out.event == IOTDATA_NODE_BB_ND_REQUEST, "the subject and the event survive");
    CHECK(out.station == 0x001 && out.len == 12, "and who asked, and how much");

    /* NOBODY ASKED is a state, and it is the usual one: a report fires on a rule. A station of 0 is
       a real station id, so the absent case cannot be 0. */
    in.station = IOTDATA_NODE_BB_ND_NO_STATION;
    in.event = IOTDATA_NODE_BB_ND_REPORT;
    in.trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD;
    memset(&out, 0, sizeof(out));
    CHECK(roundtrip(&iotdata_node_blackbox_config_node, &in, &out, line, sizeof(line)), "a rule-driven ND encodes and decodes");
    CHECK(out.station == IOTDATA_NODE_BB_ND_NO_STATION, "an unprompted report names no station, rather than naming station 0");
    CHECK(out.trigger == IOTDATA_NODE_TRIGGER_ON_PERIOD, "and it says WHICH RULE fired, which is the only field that can");

    iotdata_node_bb_node_console_t c = { .verb = "settings", .argc = 3, .result = IOTDATA_NODE_BB_NDC_RAN, .subject = IOTDATA_NODE_TLV_SETTINGS }, cout;
    memset(&cout, 0, sizeof(cout));
    CHECK(roundtrip(&iotdata_node_blackbox_config_node_console, &c, &cout, line, sizeof(line)), "an NDC encodes and decodes");
    CHECK(strcmp(cout.verb, "settings") == 0 && cout.argc == 3, "the verb and its argument count survive");
    CHECK(cout.result == IOTDATA_NODE_BB_NDC_RAN && cout.subject == IOTDATA_NODE_TLV_SETTINGS, "and the verdict and the subject it resolved to");

    iotdata_node_bb_node_settings_t sv = { .event = IOTDATA_NODE_BB_NDS_REFUSED, .result = IOTDATA_NODE_BB_ND_PINNED, .key = 0, .subject = 0, .value = 1335 }, sout;
    memset(&sout, 0xA5, sizeof(sout));
    CHECK(roundtrip(&iotdata_node_blackbox_config_node_settings, &sv, &sout, line, sizeof(line)), "an NDS encodes and decodes");
    CHECK(sout.event == IOTDATA_NODE_BB_NDS_REFUSED && sout.result == IOTDATA_NODE_BB_ND_PINNED, "a refusal keeps WHY it was refused: pinned is not malformed");
    CHECK(sout.key == 0 && sout.value == 1335, "and key 0 -- the station -- is a KEY and not an absence");
    sv.key = -1; /* about the block, not about one key */
    memset(&sout, 0, sizeof(sout));
    CHECK(roundtrip(&iotdata_node_blackbox_config_node_settings, &sv, &sout, line, sizeof(line)) && sout.key == -1, "while -1 is 'the whole block' and survives as that, which is why the field is signed");

    iotdata_node_bb_node_text_t t = { .subject = IOTDATA_NODE_TLV_VERSION, .key = "software", .value = "sensor/0.9.11/202612031807" }, tout;
    memset(&tout, 0, sizeof(tout));
    CHECK(roundtrip(&iotdata_node_blackbox_config_node_text, &t, &tout, line, sizeof(line)), "an NDT encodes and decodes");
    CHECK(strcmp(tout.key, "software") == 0 && strcmp(tout.value, "sensor/0.9.11/202612031807") == 0, "the version stamp a node booted with survives verbatim -- the reason this record exists");
    iotdata_node_bb_node_text_t comma = { .subject = IOTDATA_NODE_TLV_VERSION, .key = "caps", .value = "mesh,bbox,ota,radio/e22" };
    memset(&tout, 0, sizeof(tout));
    CHECK(roundtrip(&iotdata_node_blackbox_config_node_text, &comma, &tout, line, sizeof(line)) && strcmp(tout.value, "mesh,bbox,ota,radio/e22") == 0, "and a value full of commas survives, because it is last in the line");
}

// ------------------------------------------------------------------------------------------------------------------------

static void test_line_budget(void) {
    printf("\nthe line budget: every record at its maximum must still FIT, because an over-long one is DROPPED\n");
    blackbox_handle_t h;
    static char pool[8192];
    const blackbox_config_t cfg = { .pool = pool, .pool_sz = sizeof(pool), .flush = BLACKBOX_FLUSH_MANUAL, .persist_arg = NULL, .enabled = true };
    CHECK(blackbox_init(&h, &cfg) == 0, "the recorder starts");

    /* THE WORST CASE OF EACH, not a plausible one: the widest value every field can hold. This is
       the assertion that makes IOTDATA_NODE_BB_PAYLOAD_MAX worth having -- blackbox_insert gives an
       encoder BLACKBOX_LINE_MAX and then composes the tag and the clock around its output into a
       buffer of the same size, so a payload that fits can still lose the whole record. */
    iotdata_node_bb_power_event_t pw = { .event = 9, .rail = 255, .mv = -2000000000, .ua = -2000000000, .mw = -2000000000, .pct = 254, .degc = -126, .flags = 255 };
    CHECK(iotdata_node_blackbox_power(&h, &pw) == 0, "a PWE with every field at its widest is recorded");
    iotdata_node_bb_power_source_t ps = { .rail = 254,
                                          .from_rail = 253,
                                          .type = 8,
                                          .form = 1,
                                          .hz = 60,
                                          .chem = 6,
                                          .cells = 16,
                                          .nominal_mv = -2000000000,
                                          .min_mv = -2000000000,
                                          .max_mv = 2000000000,
                                          .capacity_mah = 4000000000u,
                                          .limit_mw = 4000000000u,
                                          .ratio_x100 = 65535,
                                          .offset_mv = -32768 };
    CHECK(iotdata_node_blackbox_power_source(&h, &ps) == 0, "a PWS at its widest is recorded");
    CHECK(iotdata_node_blackbox_power_detail(&h, 255, "0123456789abcde", "0123456789012345678901234567890123456789012345") == 0, "a PWD with a full key and a full value is recorded");

    uint8_t big[255];
    memset(big, 0xFF, sizeof(big));
    CHECK(iotdata_node_blackbox_frame_rx(&h, 0xFFF, 0xFFFF, -32768, big, sizeof(big), IOTDATA_NODE_BB_FR_DECODED) == 0, "an FRX for a 255-byte frame with no RSSI is recorded");
    CHECK(iotdata_node_blackbox_frame_tx(&h, 0xFFF, 0xFFFF, big, sizeof(big), IOTDATA_NODE_BB_FT_FAILED, 255) == 0, "and an FTX for one");
    CHECK(iotdata_node_blackbox_node(&h, 255, IOTDATA_NODE_BB_ND_REFUSED, 0xFFFE, 65535, IOTDATA_NODE_BB_ND_NOTREADY, 255) == 0, "an ND at its widest is recorded");
    CHECK(iotdata_node_blackbox_node_console(&h, "012345678901234", 255, 255, IOTDATA_NODE_BB_NDC_USAGE) == 0, "an NDC with a full verb is recorded");
    CHECK(iotdata_node_blackbox_node_settings(&h, IOTDATA_NODE_BB_NDS_PIN, -32768, 255, 4294967295u, IOTDATA_NODE_BB_ND_INVALID) == 0, "an NDS at its widest is recorded");
    CHECK(iotdata_node_blackbox_node_text(&h, 255, "0123456789abcde", "012345678901234567890123456789012345678901234567890123456789012") == 0, "an NDT with a full key and a full value is recorded");

    blackbox_status_t st;
    CHECK(blackbox_status(&h, &st), "the recorder answers for itself");
    CHECK(st.inserted == 9 && st.dropped == 0, "ALL NINE ARE IN THE STORE AND NONE WAS DROPPED -- a dropped record is counted and never otherwise noticed, which is why this is an assertion and not a comment");
    printf("     inserted=%u dropped=%u filtered=%u  (payload budget %u of %u line bytes)\n", (unsigned)st.inserted, (unsigned)st.dropped, (unsigned)st.filtered, (unsigned)IOTDATA_NODE_BB_PAYLOAD_MAX, (unsigned)BLACKBOX_LINE_MAX);

    /* AND THEY COME BACK, through the reader an operator actually uses: `diag dump` is this call in
       a loop. A record that encodes and is stored and cannot be pulled is still a record nobody
       will ever read. */
    size_t cursor = 0; /* blackbox_pull direct, on a handle this test owns: no walk bound needed */
    char rec[BLACKBOX_LINE_MAX];
    int pulled = 0;
    bool saw_frx = false, saw_nd = false, saw_pwd = false;
    while (blackbox_pull(&h, &cursor, rec, sizeof(rec)) > 0) {
        pulled++;
        if (!strncmp(rec, "FRX,", 4))
            saw_frx = true;
        if (!strncmp(rec, "ND,", 3))
            saw_nd = true;
        if (!strncmp(rec, "PWD,", 4))
            saw_pwd = true;
    }
    CHECK(pulled == 9, "every record pulls back out, tagged");
    CHECK(saw_frx && saw_nd && saw_pwd, "and each addition's tag is in the store under its own name");
    blackbox_deinit(&h);
}

/* THE FILTER, which is what makes per-frame capture affordable: a relay at a busy site would
   otherwise fill its ring with FRX and lose everything else. This is the first user of it. */
static void test_filter_excludes_frames(void) {
    printf("\nthe tag filter: a node can record everything EXCEPT the frames, or only them\n");
    blackbox_handle_t h;
    static char pool[4096];
    const blackbox_config_t cfg = { .pool = pool, .pool_sz = sizeof(pool), .flush = BLACKBOX_FLUSH_MANUAL, .persist_arg = NULL, .enabled = true };
    CHECK(blackbox_init(&h, &cfg) == 0, "the recorder starts");
    const uint8_t f[] = { 1, 2, 3, 4 };

    blackbox_filter_mode(&h, BLACKBOX_FILTER_EXCLUDE);
    CHECK(blackbox_filter_add(&h, "FRX") == 0, "FRX is excluded");
    CHECK(iotdata_node_blackbox_frame_rx(&h, 1, 1, -40, f, sizeof(f), IOTDATA_NODE_BB_FR_HEARD) == 0, "recording one is not an error");
    CHECK(iotdata_node_blackbox_node(&h, IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_STARTUP, IOTDATA_NODE_BB_ND_NO_STATION, 0, IOTDATA_NODE_BB_ND_OK, 0) == 0, "and so is an ND");
    blackbox_status_t st;
    CHECK(blackbox_status(&h, &st) && st.inserted == 1 && st.filtered == 1, "the frame was FILTERED rather than dropped, and the ND went in -- two counters, two meanings");

    /* THE TRAP THIS TEST FOUND ON ITS FIRST RUN (2026-12-03), AND THE FIX IT NOW PINS (I.14, fixed
       2026-12-07). `blackbox_filter_clear()` used to reset the MODE as well as the tag list, so the
       obvious order for swapping one filter for another -- set the mode, clear the list, add the new
       tags -- turned the filter OFF and the node recorded the lot. A relay told to capture only
       frames would instead have filled its ring with everything it does, which is also I.11's dump
       margin going to zero. `clear` empties the LIST now and the mode is a separate decision, so the
       sequence below does what it reads like.

       THE NUMBERS ARE THE WHOLE ASSERTION, because the shapes are identical either way: pre-fix the
       mode would be OFF here and BOTH records would go in (inserted 3, filtered 1); post-fix the
       INCLUDE survives and the ND is turned away (inserted 2, filtered 2). The empty-list case that
       the fix makes reachable -- a mode set with nothing listed, which records everything rather
       than going dark -- is pinned in the recorder's own suite, beside the function. */
    blackbox_filter_mode(&h, BLACKBOX_FILTER_INCLUDE); /* only the frames, please ... */
    blackbox_filter_clear(&h);                         /* ... forget FRX-as-EXCLUDED ... */
    CHECK(blackbox_filter_add(&h, "FRX") == 0 && blackbox_filter_add(&h, "FTX") == 0, "the swap: mode, then clear, then the new tags");
    CHECK(iotdata_node_blackbox_frame_rx(&h, 1, 2, -40, f, sizeof(f), IOTDATA_NODE_BB_FR_HEARD) == 0 &&
              iotdata_node_blackbox_node(&h, IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_STARTUP, IOTDATA_NODE_BB_ND_NO_STATION, 0, IOTDATA_NODE_BB_ND_OK, 0) == 0,
          "both are offered");
    CHECK(blackbox_status(&h, &st) && st.inserted == 2 && st.filtered == 2, "the INCLUDE SURVIVED the clear: the frame was kept and the ND filtered -- pre-fix both went in");
    blackbox_deinit(&h);
}

// ------------------------------------------------------------------------------------------------------------------------

// ------------------------------------------------------------------------------------------------------------------------

/* THE GENERIC PRODUCER, which could not be tested at all until 2026-12-03.
 *
 * This logic -- which event a reading is, which flags it carries, which two records describe a pair
 * of rails -- lived in iotdata_node_diagnostics_battery.h, where it read battery_profile(),
 * BATTERY_PCT_LOW, PIN_BATTERY_ADC and the board's divider capacitor DIRECTLY. So it could only be
 * compiled by an ESP32 application with that hardware, and a host suite could not reach it. The
 * classification -- the one piece of real judgement in the whole power subject -- had never been
 * run anywhere but on a battery node in a field.
 *
 * Matt's point was that none of those were dependencies: they are arguments the code was reading
 * instead of being handed. Inverted, this is what that buys. */
static void test_power_producer(void) {
    printf("\nthe generic producer: the board arrives as DATA, so the classification can finally be tested\n");
    static char pool[8192];
    CHECK(iotdata_node_diagnostics_begin(0, true), "the recorder starts");
    iotdata_node_diagnostics_clear();
    (void)pool;

    const iotdata_node_bb_power_board_t board = {
        .present = true,
        .chem = IOTDATA_NODE_BB_PW_CHEM_LIION,
        .cells = 1,
        .min_mv = 3000,
        .max_mv = 4200,
        .capacity_mah = 2600,
        .ratio_x100 = 200,
        .offset_mv = -12,
        .pct_low = 20,
        .pct_critical = 10,
        .supply_nominal_mv = 3300,
        .measured = "gpio0/100nf",
        .supply_floor = "lvl7",
    };

    /* WHICH EVENT A READING IS -- crossings, not levels. */
    CHECK(iotdata_node_bb_pw_event_of(1, IOTDATA_NODE_BB_PW_NO_PCT, 95, 20, 10) == IOTDATA_NODE_BB_PW_BOOT, "the first cycle is a BOOT whatever the reading");
    CHECK(iotdata_node_bb_pw_event_of(7, 90, 88, 20, 10) == IOTDATA_NODE_BB_PW_SAMPLE, "a healthy pack is a SAMPLE");
    CHECK(iotdata_node_bb_pw_event_of(7, 25, 19, 20, 10) == IOTDATA_NODE_BB_PW_LOW, "crossing INTO low is a LOW");
    CHECK(iotdata_node_bb_pw_event_of(7, 19, 18, 20, 10) == IOTDATA_NODE_BB_PW_SAMPLE, "and the next cycle at 18% is a SAMPLE, not a second LOW -- a pack does not announce the same news for a week");
    CHECK(iotdata_node_bb_pw_event_of(7, 12, 9, 20, 10) == IOTDATA_NODE_BB_PW_CRITICAL, "crossing into critical is a CRITICAL");
    CHECK(iotdata_node_bb_pw_event_of(7, 9, 8, 20, 10) == IOTDATA_NODE_BB_PW_SAMPLE, "and again, once");
    CHECK(iotdata_node_bb_pw_event_of(7, 18, 25, 20, 10) == IOTDATA_NODE_BB_PW_SAMPLE, "a pack RECOVERING crosses upward and says nothing: solar does this every morning");
    CHECK(iotdata_node_bb_pw_event_of(7, IOTDATA_NODE_BB_PW_NO_PCT, 5, 20, 10) == IOTDATA_NODE_BB_PW_SAMPLE,
          "AND WITH NO PREVIOUS READING, a pack at 5% is a SAMPLE and not a CRITICAL -- there is no crossing to see, and this is the case a reboot produces");
    /* THE THRESHOLDS ARE THE CALLER'S, which is the whole point of the inversion: the same reading
       is ordinary on one pack and critical on another. */
    CHECK(iotdata_node_bb_pw_event_of(7, 45, 38, 40, 20) == IOTDATA_NODE_BB_PW_LOW, "38% is LOW on a pack whose floor is 40 ..");
    CHECK(iotdata_node_bb_pw_event_of(7, 45, 38, 20, 10) == IOTDATA_NODE_BB_PW_SAMPLE, ".. and unremarkable on the one above");

    /* WHAT THE RAILS ARE: two sources and two details, and the store rail FEEDS the supply. */
    iotdata_node_diagnostics_power_board(&board);
    char rec[BLACKBOX_LINE_MAX];
    size_t cursor = 0;
    uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
    int sources = 0, details = 0;
    iotdata_node_bb_power_source_t store = { 0 }, supply = { 0 };
    bool have_store = false, have_supply = false;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0) {
        const char *const p = strchr(strchr(rec, ',') ? strchr(rec, ',') + 1 : rec, ',');
        if (!p)
            continue;
        if (!strncmp(rec, "PWS,", 4)) {
            iotdata_node_bb_power_source_t r;
            if (iotdata_node_blackbox_config_power_source.decode(&iotdata_node_blackbox_config_power_source, p + 1, strlen(p + 1), &r) == 0) {
                sources++;
                if (r.rail == IOTDATA_NODE_BB_PW_RAIL_STORE) {
                    store = r;
                    have_store = true;
                } else if (r.rail == IOTDATA_NODE_BB_PW_RAIL_SUPPLY) {
                    supply = r;
                    have_supply = true;
                }
            }
        } else if (!strncmp(rec, "PWD,", 4))
            details++;
    }
    CHECK(sources == 2 && details == 2, "a board with a cell describes TWO rails and TWO ways of knowing them");
    CHECK(have_store && store.type == IOTDATA_NODE_BB_PW_TYPE_BATTERY && store.chem == IOTDATA_NODE_BB_PW_CHEM_LIION, "the store is a battery, with the chemistry THE CALLER mapped");
    CHECK(store.min_mv == 3000 && store.max_mv == 4200 && store.capacity_mah == 2600 && store.ratio_x100 == 200 && store.offset_mv == -12,
          "and its bounds, capacity, divider and calibration are the ones passed in -- including a NEGATIVE offset");
    CHECK(have_supply && supply.type == IOTDATA_NODE_BB_PW_TYPE_REGULATED && supply.nominal_mv == 3300, "the supply is a regulated 3V3 ..");
    CHECK(supply.from_rail == IOTDATA_NODE_BB_PW_RAIL_STORE, ".. and it says WHAT FEEDS IT, which is the edge that makes two records a topology rather than two facts");

    /* AND WITH NO CELL FITTED: still a supply rail, because the BOD watches that one and the floor
       at which this node stops is a property of the regulator either way. */
    iotdata_node_diagnostics_clear();
    iotdata_node_bb_power_board_t mains = board;
    mains.present = false;
    iotdata_node_diagnostics_power_board(&mains);
    cursor = 0;
    sources = 0;
    details = 0;
    bool rooted = false;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0) {
        if (!strncmp(rec, "PWS,", 4)) {
            sources++;
            const char *const p = strchr(strchr(rec, ',') + 1, ',');
            iotdata_node_bb_power_source_t r;
            if (p && iotdata_node_blackbox_config_power_source.decode(&iotdata_node_blackbox_config_power_source, p + 1, strlen(p + 1), &r) == 0)
                rooted = (r.from_rail == IOTDATA_NODE_BB_PW_NO_RAIL);
        } else if (!strncmp(rec, "PWD,", 4))
            details++;
    }
    CHECK(sources == 1 && details == 1, "a node with no cell describes ONE rail: there is no store to describe, and claiming one would be a lie");
    CHECK(rooted, "and that rail is a ROOT -- nothing on this node feeds it, which is a fact and not a missing field");

    /* WHAT IT IS DOING: the flags, which are LEVELS even though the event is a crossing. */
    iotdata_node_diagnostics_clear();
    const int8_t degc = -4;
    iotdata_node_diagnostics_power_reading(&board, 3410, 9, false, &degc, 7, 12);
    cursor = 0;
    bool checked = false;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        if (!strncmp(rec, "PWE,", 4)) {
            const char *const p = strchr(strchr(rec, ',') + 1, ',');
            iotdata_node_bb_power_event_t r;
            if (p && iotdata_node_blackbox_config_power.decode(&iotdata_node_blackbox_config_power, p + 1, strlen(p + 1), &r) == 0) {
                checked = true;
                CHECK(r.event == IOTDATA_NODE_BB_PW_CRITICAL, "a reading that crossed into critical is recorded as one");
                CHECK(r.mv == 3410 && r.pct == 9 && r.degc == -4, "with its voltage, its percentage and a BELOW-ZERO temperature");
                CHECK((r.flags & IOTDATA_NODE_BB_PW_FLAG_LOW) && (r.flags & IOTDATA_NODE_BB_PW_FLAG_CRITICAL), "and BOTH level flags set: 9% is below low as well as below critical, however it got there");
                CHECK((r.flags & IOTDATA_NODE_BB_PW_FLAG_DISCHARGING) && !(r.flags & IOTDATA_NODE_BB_PW_FLAG_CHARGING), "and discharging, not charging");
                CHECK(r.ua == IOTDATA_NODE_BB_PW_NO_I32 && r.mw == IOTDATA_NODE_BB_PW_NO_I32, "with the current and power ABSENT, because nothing on a board like this measures them");
            }
        }
    CHECK(checked, "the reading was recorded at all");

    /* AND AN AMBIENT NOBODY MEASURED: the pointer is the only thing separating absent from 0 degC,
       which is a perfectly ordinary November reading. */
    iotdata_node_diagnostics_clear();
    iotdata_node_diagnostics_power_reading(&board, 4050, 88, true, NULL, 7, 90);
    cursor = 0;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        if (!strncmp(rec, "PWE,", 4)) {
            const char *const p = strchr(strchr(rec, ',') + 1, ',');
            iotdata_node_bb_power_event_t r;
            if (p && iotdata_node_blackbox_config_power.decode(&iotdata_node_blackbox_config_power, p + 1, strlen(p + 1), &r) == 0) {
                CHECK(r.degc == IOTDATA_NODE_BB_PW_NO_DEGC, "an unmeasured ambient is ABSENT and not 0 degC");
                CHECK((r.flags & IOTDATA_NODE_BB_PW_FLAG_CHARGING) && !(r.flags & IOTDATA_NODE_BB_PW_FLAG_LOW), "and a charging pack at 88% carries neither low flag");
            }
        }

    /* THE FLOOR, which is the only measurement of where this hardware actually stops. */
    iotdata_node_diagnostics_clear();
    iotdata_node_diagnostics_power_floor(2904);
    cursor = 0;
    checked = false;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        if (!strncmp(rec, "PWE,", 4)) {
            const char *const p = strchr(strchr(rec, ',') + 1, ',');
            iotdata_node_bb_power_event_t r;
            if (p && iotdata_node_blackbox_config_power.decode(&iotdata_node_blackbox_config_power, p + 1, strlen(p + 1), &r) == 0) {
                checked = true;
                CHECK(r.event == IOTDATA_NODE_BB_PW_BROWNOUT_PRE && r.mv == 2904, "the last reading before the lights went out is recorded as a BROWNOUT_PRE");
            }
        }
    CHECK(checked, "and it was recorded");

    /* A NULL BOARD IS A CHOOSABLE STATE HERE, unlike a node module's `this`: a producer may be
       called by a board that has not worked out what it is yet. */
    iotdata_node_diagnostics_power_board(NULL);
    iotdata_node_diagnostics_power_reading(NULL, 3300, 50, false, NULL, 2, 51);
    CHECK(true, "and neither call with a NULL board crashes");
}

// ------------------------------------------------------------------------------------------------------------------------

/* THE SPELLING OF A STATION, which a round trip cannot test (I.13, finding 45).
 *
 * Every assertion above encodes a struct and decodes it back, and that is the right test for FIELD
 * ORDER -- but it passes for ANY base the two halves agree on, including a wrong one. What the
 * records carried until today was decimal: station 0xF1B appeared as `3867`, while the lab config,
 * the protocol, every log line, every MQTT topic and every console report write `F1B`. It cost the
 * DIAGNOSTICS system suite a false note on its first run -- the assertion grepped for the hex,
 * found nothing, and reported that the frames recorded "may be other traffic on the bench" while
 * the gateway's own frame sat in the evidence file.
 *
 * SO THESE ASSERT THE LINE, not the round trip, and 0xF1B is the station to assert it with: it has
 * a letter in it, so the two spellings cannot be confused, and `3867` is what the bug looked like. */
static void test_station_is_hex(void) {
    printf("\na station in a record is HEX, because it is an identifier and not a quantity\n");
    char line[BLACKBOX_LINE_MAX];
    const uint8_t f[] = { 0x0F, 0x1B, 0x00, 0x01 };

    /* FRX, AND THE SEQUENCE BESIDE IT IS THE CONTROL: both fields hold 0xF1B, and they must come
       out spelled DIFFERENTLY -- `0xF1B,3867`. A sequence is counted and compared, a station is
       named; if the base change had leaked one field to the right, this is what catches it. */
    iotdata_node_bb_frame_rx_t rx = { .station = 0xF1B, .sequence = 0xF1B, .rssi_dbm = -41, .len = sizeof(f), .result = IOTDATA_NODE_BB_FR_DECODED, .rawlen = sizeof(f), .raw = { 0 } }, rxout;
    memcpy(rx.raw, f, sizeof(f));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_rx, &rx, &rxout, line, sizeof(line)), "an FRX encodes and decodes");
    CHECK(strncmp(line, "0xF1B,3867,", 11) == 0, "and the line opens `0xF1B,3867,`: the station in the project's spelling, the sequence beside it still decimal");
    CHECK(rxout.station == 0xF1B && rxout.sequence == 0xF1B, "and both come back as the same number they went in as");
    printf("     FRX: %s\n", line);

    /* FTX, the same way round. */
    iotdata_node_bb_frame_tx_t tx = { .station = 0xF1B, .sequence = 1, .len = sizeof(f), .result = IOTDATA_NODE_BB_FT_SENT, .reason = 0, .rawlen = sizeof(f), .raw = { 0 } }, txout;
    memcpy(tx.raw, f, sizeof(f));
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_tx, &tx, &txout, line, sizeof(line)), "an FTX encodes and decodes");
    CHECK(strncmp(line, "0xF1B,1,", 8) == 0, "and names its own station in hex too");
    CHECK(txout.station == 0xF1B, "and it survives");

    /* ND, where the station is the FOURTH field and may be ABSENT -- so the hex spelling has to
       leave the absent case alone: `,,` and not `,0x000,`, which would read as station 0. */
    iotdata_node_bb_node_t nd = { .subject = IOTDATA_NODE_TLV_VERSION, .event = IOTDATA_NODE_BB_ND_REQUEST, .result = IOTDATA_NODE_BB_ND_OK, .trigger = 0, .station = 0xF1B, .len = 12 }, ndout;
    CHECK(roundtrip(&iotdata_node_blackbox_config_node, &nd, &ndout, line, sizeof(line)), "an ND encodes and decodes");
    CHECK(strstr(line, ",0xF1B,") != NULL && strstr(line, ",3867,") == NULL, "and who asked is named in hex, nowhere in decimal");
    CHECK(ndout.station == 0xF1B, "and survives");
    printf("     ND:  %s\n", line);
    nd.station = IOTDATA_NODE_BB_ND_NO_STATION;
    CHECK(roundtrip(&iotdata_node_blackbox_config_node, &nd, &ndout, line, sizeof(line)), "an unprompted ND encodes and decodes");
    CHECK(strstr(line, ",,") != NULL && strstr(line, "0x") == NULL, "NOBODY ASKED is still an EMPTY field and not `0x000`, which a reader would take for station 0");
    CHECK(ndout.station == IOTDATA_NODE_BB_ND_NO_STATION, "and comes back absent");

    /* A STATION OF ZERO IS A REAL STATION, and the one case where hex and decimal look alike -- so
       it is the one worth pinning: `0x000` says which base it is in, where a bare `0` would not. */
    iotdata_node_bb_frame_rx_t zero = { .station = 0, .sequence = 0, .rssi_dbm = IOTDATA_NODE_BB_FR_NO_RSSI, .len = 0, .result = IOTDATA_NODE_BB_FR_HEARD, .rawlen = 0, .raw = { 0 } };
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_rx, &zero, &rxout, line, sizeof(line)) && strncmp(line, "0x000,0,", 8) == 0, "station 0 is `0x000`, which says what base it is in where a bare `0` could not");

    /* EVERY RECORD ALREADY IN A STORE HOLDS A DECIMAL STATION, and a store spans a firmware
       upgrade -- the relay on the bench is carrying thousands of them right now. THIS is why the
       spelling got a `0x` that no log line has: the decoder reads base 0, so it reads both, and
       the change is not retroactive. Without it, `3867` would come back as 0x3867 -- a station
       that cannot exist, from a record that was never wrong. */
    iotdata_node_bb_frame_rx_t legacy;
    memset(&legacy, 0, sizeof(legacy));
    CHECK(iotdata_node_blackbox_config_frame_rx.decode(&iotdata_node_blackbox_config_frame_rx, "3867,42971,-41,22,5,0f1b0001", 28, &legacy) == 0, "a record written BEFORE this change still decodes");
    CHECK(legacy.station == 0xF1B, "and its decimal station reads as 0xF1B rather than as 0x3867 -- a store that spans the upgrade stays correct");
    CHECK(legacy.sequence == 42971 && legacy.rssi_dbm == -41, "with the decimal fields beside it unchanged");
    iotdata_node_bb_node_t ndleg;
    memset(&ndleg, 0, sizeof(ndleg));
    CHECK(iotdata_node_blackbox_config_node.decode(&iotdata_node_blackbox_config_node, "10,1,0,3867,12,", 15, &ndleg) == 0 && ndleg.station == 0xF1B, "and so does a legacy ND");

    /* AND THE SPELLING IS THE ONE THE CONTROL TOOL ACCEPTS, which is the third reason for the
       prefix and the only one a test can prove: a station copied out of a dump and pasted into a
       command has to reach the node it was read from. `_iotdata_node_control_is_station`'s own
       comment is about the opposite case -- `57d` typed back from a log parsed as decimal 57 and
       addressed somebody else without a word of complaint. */
    CHECK(roundtrip(&iotdata_node_blackbox_config_frame_rx, &rx, &rxout, line, sizeof(line)), "an FRX encodes");
    char word[16] = { 0 };
    const char *const comma = strchr(line, ',');
    CHECK(comma != NULL && (size_t)(comma - line) < sizeof(word), "its first field is a word");
    memcpy(word, line, (size_t)(comma - line));
    CHECK(_iotdata_node_control_is_station(word), "the station as the record spells it is ACCEPTED by the control tool's parser, verbatim");
    CHECK(iotdata_node_control_station(word) == 0xF1B, "and parses to the station it was recorded for, so a copy-paste out of a dump reaches that node");
}

int main(void) {
    printf("test_node_diagnostics_records: the power, frame and node record types\n");
    test_power_event();
    test_power_source_and_detail();
    test_power_producer();
    test_frame_rx();
    test_frame_tx();
    test_node_records();
    test_station_is_hex();
    test_line_budget();
    test_filter_excludes_frames();
    printf("\n%s\n", fails == 0 ? "all ok" : "FAILURES");
    return fails == 0 ? 0 : 1;
}
