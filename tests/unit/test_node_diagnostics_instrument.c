// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_diagnostics_instrument.c - the INSTRUMENTATION, not the records: does driving a node
// actually put anything in the store, and is it the right thing?
//
// THE RECORDS HAVE THEIR OWN SUITE (test_node_diagnostics_records.c) and a passing codec proves
// nothing about whether anybody calls it. This file is the other half: it builds a node, sends it
// frames, types at its console and writes its settings, and then reads the store back to see what
// the platform said about itself.
//
// IT IS ALSO THE ONLY TEST OF THE INCLUDE ORDER, and that is the point of putting it here. The
// seam is a macro that each instrumented header no-ops for itself, so including
// iotdata_node_diagnostics_node.h too LATE gives a node that compiles, runs, records nothing, and
// says nothing about it. The order below is the required one; get it wrong and this file does not
// compile, by #error. The run-time half of the same guard is the assertion in main().
//
// WHAT A READER SHOULD TAKE FROM THE ASSERTIONS: every one of them is of the form "this happened
// and the store knows", because the failure being hunted is a node that works perfectly and
// remembers nothing -- which is what every one of these call sites was until today.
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
#include "device/d_format.h"
#include "device/d_console_linux.h" /* the console's platform half: stamp, heap, restart, line_read */
#include "iotdata_node_utils.h"
#include "iotdata_node_version.h"
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"
#include "iotdata_node_partial.h"
#include "iotdata_node_variant.h"
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_state.h"

/* THE RECORDER AND ITS NODE ADDITION, BEFORE THE HEADERS THEY INSTRUMENT. This is the order the
   addition's own #error enforces; it is written out here because a test that depends on an order
   should say so where the order is. */
#define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#include "iotdata_node_diagnostics.h"
#include "iotdata_node_diagnostics_frame.h" /* the widest record in the module, which is what the staging-buffer assertion needs */
#include "iotdata_node_diagnostics_node.h"

#include "iotdata_node_settings.h"
#include "iotdata_node_firmware.h"
#include "iotdata_node_runtime.h"
#include "iotdata_node_schedule.h"
#include "iotdata_node_console.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

// ------------------------------------------------------------------------------------------------------------------------
// reading the store back: the assertions are all "is there a record that says X"
// ------------------------------------------------------------------------------------------------------------------------

/* The payload of a record line, past the tag and the clock. There is no helper for this in
   blackbox.h -- which is of a piece with nothing ever having called a decoder. */
static const char *payload_of(const char *line) {
    const char *p = strchr(line, ',');
    p = p ? strchr(p + 1, ',') : NULL;
    return p ? p + 1 : NULL;
}

/* COUNT THE RECORDS OF ONE TAG THAT MATCH A PREDICATE, which is how every assertion below is
   phrased: the store is a log, so the question is never "what is in slot 3" but "did this happen".
   `want` is NULL to count every record of that tag. */
typedef bool (*match_fn)(const char *payload);
static int store_count(const char *const tag, const match_fn want) {
    size_t cursor = 0;
    uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
    char rec[BLACKBOX_LINE_MAX];
    const size_t taglen = strlen(tag);
    int n = 0;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        if (!strncmp(rec, tag, taglen) && rec[taglen] == ',') {
            const char *const p = payload_of(rec);
            if (p && (!want || want(p)))
                n++;
        }
    return n;
}

/* The ND fields, decoded with the SHIPPED decoder rather than by string matching -- the same
   argument as test_node_receive.c's: a test that reads the bytes its own way tests its own way. */
static bool nd_of(const char *const payload, iotdata_node_bb_node_t *const out) {
    memset(out, 0, sizeof(*out));
    return iotdata_node_blackbox_config_node.decode(&iotdata_node_blackbox_config_node, payload, strlen(payload), out) == 0;
}
static bool nds_of(const char *const payload, iotdata_node_bb_node_settings_t *const out) {
    memset(out, 0, sizeof(*out));
    return iotdata_node_blackbox_config_node_settings.decode(&iotdata_node_blackbox_config_node_settings, payload, strlen(payload), out) == 0;
}
static bool ndc_of(const char *const payload, iotdata_node_bb_node_console_t *const out) {
    memset(out, 0, sizeof(*out));
    return iotdata_node_blackbox_config_node_console.decode(&iotdata_node_blackbox_config_node_console, payload, strlen(payload), out) == 0;
}

static uint8_t want_subject = 0, want_event = 0, want_result = 0;
static bool nd_matches(const char *const payload) {
    iotdata_node_bb_node_t r;
    return nd_of(payload, &r) && r.subject == want_subject && r.event == want_event && r.result == want_result;
}
static uint8_t want_nds_event = 0;
static bool nds_matches(const char *const payload) {
    iotdata_node_bb_node_settings_t r;
    return nds_of(payload, &r) && r.event == want_nds_event;
}
static int count_nd(const uint8_t subject, const iotdata_node_bb_nd_event_t event, const iotdata_node_bb_nd_result_t result) {
    want_subject = subject;
    want_event = (uint8_t)event;
    want_result = (uint8_t)result;
    return store_count("ND", nd_matches);
}
static int count_nds(const iotdata_node_bb_nds_event_t event) {
    want_nds_event = (uint8_t)event;
    return store_count("NDS", nds_matches);
}

// ------------------------------------------------------------------------------------------------------------------------
// the node under test
// ------------------------------------------------------------------------------------------------------------------------

static iotdata_node_t n;
static iotdata_node_settings_t settings;
static iotdata_node_version_caps_t caps;
static int tx_calls = 0;
static bool tx_ok = true;

static void st_cb(uint16_t s, iotdata_node_status_t *o) {
    (void)s;
    o->uptime_s = 42;
}
static bool tx_cb(const uint8_t *p, size_t len) {
    (void)p;
    (void)len;
    tx_calls++;
    return tx_ok;
}

static void node_begin(void) {
    iotdata_node_version_caps_init(&caps);
    iotdata_node_settings_defaults(&settings, 0x0537);
    /* `.diag` IS WHAT MAKES THE NODE ANSWER A DIAGNOSTICS REQUEST AT ALL -- the recorder being up
       is not enough, the node has to be told how to read it. A node missing this builds an EMPTY
       diagnostics report rather than failing, which is why test_dump_over_the_air's first
       assertions failed on a node that had a full store: the right answer about the wrong node. */
    static const iotdata_node_params_t params = { .caps = &caps, .variants_produced = 0x0001u, .status = st_cb, .tx = tx_cb, .settings = &settings, .receive_always = true, .diag = IOTDATA_NODE_DIAGNOSTICS_PULL };
    iotdata_node_init(&n, 0x0537, NULL, 0u);
    iotdata_node_attach(&n, &params);
}

/* A FRAME ADDRESSED TO THIS NODE carrying one TLV, built the way a gateway builds one -- through
   the encoder, because a hand-rolled frame tests the test. */
static size_t frame_of(uint8_t *const buf, const size_t size, const uint8_t type, const uint8_t *const kv, const uint8_t kvlen) {
    iotdata_encoder_t enc;
    size_t len = 0;
    if (iotdata_encode_begin(&enc, buf, size, 0, 0x0537, IOTDATA_SEQUENCE_DOWN) != IOTDATA_OK)
        return 0;
    if (iotdata_encode_tlv(&enc, type, kv, kvlen) != IOTDATA_OK)
        return 0;
    return (iotdata_encode_end(&enc, &len) == IOTDATA_OK) ? len : 0;
}

// ------------------------------------------------------------------------------------------------------------------------

static void test_request_answered(void) {
    printf("\na REQUEST off the air: asked, built, transmitted -- three records and the gap between them\n");
    iotdata_node_diagnostics_clear();
    tx_calls = 0;
    tx_ok = true;

    uint8_t kv[8];
    iotdata_kvr_t k;
    iotdata_kvr_init(&k, kv, sizeof(kv));
    iotdata_kvr_add_flag(&k, IOTDATA_NODE_TLV_VERSION); /* a bare subject, no selection: "all of version" */
    uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    const size_t flen = frame_of(frame, sizeof(frame), IOTDATA_NODE_TLV_REQUEST, kv, (uint8_t)k.len);
    CHECK(flen > 0, "the fixture builds a REQUEST frame");
    CHECK(iotdata_node_on_frame(&n, frame, flen, 1000u, NULL), "and the node acts on it");
    CHECK(tx_calls == 1, "and answers, once");

    CHECK(count_nd(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_REQUEST, IOTDATA_NODE_BB_ND_OK) == 1, "the ASK is recorded, against VERSION");
    CHECK(count_nd(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_OK) == 1, "so is the BUILD that answered it");
    CHECK(count_nd(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_TRANSMIT, IOTDATA_NODE_BB_ND_OK) == 1, "and the TRANSMIT -- the three together are what show a request answered END TO END");
    CHECK(count_nd(IOTDATA_NODE_TLV_REQUEST, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_UNKNOWN) == 0, "and nothing calls the REQUEST TLV itself unknown");

    /* the lengths are not decoration: a BUILD of 0 bytes is an empty report, which is a legitimate
       answer and a different event from a refusal */
    want_subject = IOTDATA_NODE_TLV_VERSION;
    want_event = IOTDATA_NODE_BB_ND_TRANSMIT;
    want_result = IOTDATA_NODE_BB_ND_OK;
    size_t cursor = 0;
    uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
    char rec[BLACKBOX_LINE_MAX];
    bool checked = false;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        if (!strncmp(rec, "ND,", 3) && nd_matches(payload_of(rec))) {
            iotdata_node_bb_node_t r;
            CHECK(nd_of(payload_of(rec), &r) && r.len > 8u, "the TRANSMIT record carries the FRAME's length, so the log says how much air it cost");
            CHECK(r.station == IOTDATA_NODE_BB_ND_NO_STATION, "and names no station: a down frame carries its target, not its origin, so this layer genuinely does not know who asked");
            checked = true;
        }
    CHECK(checked, "and that record was found");
}

static void test_request_for_something_unanswerable(void) {
    printf("\na REQUEST for a subject that is not reportable: recorded as UNKNOWN, not as silence\n");
    iotdata_node_diagnostics_clear();
    tx_calls = 0;

    uint8_t kv[8];
    iotdata_kvr_t k;
    iotdata_kvr_init(&k, kv, sizeof(kv));
    /* 0x1F AND NOT 0x7F (2026-12-06): 0x7F is in the SUBSYSTEM half now, so as a REQUEST key it is a
       verb with a missing action byte rather than an unanswerable question -- a different fact with
       a different record. 0x1F is below 0x40, is no TLV type this build knows (the system types stop
       at REQUEST 0x0A), and so is the thing this test is actually about. */
    iotdata_kvr_add_flag(&k, 0x1Fu); /* a subject nothing has claimed */
    uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    const size_t flen = frame_of(frame, sizeof(frame), IOTDATA_NODE_TLV_REQUEST, kv, (uint8_t)k.len);
    CHECK(iotdata_node_on_frame(&n, frame, flen, 2000u, NULL), "the frame is acted on");
    CHECK(tx_calls == 0, "and nothing is sent, which is correct");
    CHECK(count_nd(0x1Fu, IOTDATA_NODE_BB_ND_REQUEST, IOTDATA_NODE_BB_ND_UNKNOWN) == 1,
          "AND THE STORE SAYS SO -- `stat_unknown` has always counted this and never said WHICH subject, which is the difference between a typo and a manager from the future");
}

/* AND THE OTHER WAY A REQUEST KEY CAN BE UNANSWERABLE, which only exists since the verbs moved
   here: a SUBSYSTEM names a verb, a verb is its value's first byte, and an empty value names
   nothing. That is INVALID (it was malformed) and not UNKNOWN (we would have understood it), and
   the two are worth telling apart in the log -- one is a manager with a bug, the other a manager
   from the future. */
static void test_request_for_a_subsystem_with_no_action(void) {
    printf("\na REQUEST naming a subsystem with no action byte: recorded as INVALID, not UNKNOWN\n");
    iotdata_node_diagnostics_clear();
    tx_calls = 0;

    uint8_t kv[8];
    iotdata_kvr_t k;
    iotdata_kvr_init(&k, kv, sizeof(kv));
    iotdata_kvr_add_flag(&k, IOTDATA_NODE_SUBJECT_NODE); /* a real subsystem, and no verb in it */
    uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    const size_t flen = frame_of(frame, sizeof(frame), IOTDATA_NODE_TLV_REQUEST, kv, (uint8_t)k.len);
    CHECK(iotdata_node_on_frame(&n, frame, flen, 2000u, NULL), "the frame is acted on");
    CHECK(tx_calls == 0, "and nothing is sent: there was no question in it either");
    CHECK(count_nd(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_INVALID) == 1, "and the store says which subsystem, and that it was malformed rather than unimplemented");
}

/* TWO WAYS A TLV CAN REACH A NODE AND BE DROPPED, and since the dispatch gained an UNRECEIVABLE arm
 * they are different records rather than one. Both are tested here because the pair is the whole
 * value of naming the type at all: a frame that arrives, decodes and is dropped whole used to look
 * exactly like one that was never heard, and now it also says WHY it was dropped.
 *
 *   UNRECEIVABLE  the type is one this node only ever TRANSMITS -- a STATUS report sent TO a node.
 *                 The vocabulary is shared, so we know precisely what it is; nothing receives one.
 *                 That is a manager with the direction backwards, and it will never work.
 *   UNKNOWN       the type is not in this build's vocabulary at all. That is an older node meeting
 *                 a newer manager, and the same frame may work perfectly after an update.
 *
 * ONE IS A BUG AND THE OTHER IS A VERSION SKEW, which is why they are worth telling apart in a log
 * an operator reads: the first will never come right on its own and the second might. */
static void test_a_tlv_that_cannot_be_received(void) {
    printf("\na TLV this node only ever SENDS: the frame decoded and was dropped as unreceivable\n");
    iotdata_node_diagnostics_clear();
    uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    const uint8_t body[] = { 0x01, 0x02 };
    const size_t flen = frame_of(frame, sizeof(frame), IOTDATA_NODE_TLV_STATUS, body, (uint8_t)sizeof(body)); /* a REPORT sent TO a node: nothing processes one */
    CHECK(flen > 0, "the fixture builds it");
    (void)iotdata_node_on_frame(&n, frame, flen, 3000u, NULL);
    CHECK(count_nd(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_UNRECEIVABLE) == 1, "the unhandled TLV is named, and named UNRECEIVABLE: a report sent TO a node is a direction error, not a dialect we lack");
    CHECK(count_nd(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_UNKNOWN) == 0, "and NOT unknown, which is what it used to say -- the two readings send an operator to different places");
}

static void test_a_tlv_with_no_handler(void) {
    printf("\na TLV this build has no vocabulary for at all: dropped whole, and recorded as unknown\n");
    iotdata_node_diagnostics_clear();
    uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    const uint8_t body[] = { 0x01, 0x02 };
    /* 0x1F IS NO TLV TYPE THIS BUILD KNOWS -- the system types stop at REQUEST (0x0A) and every one
       of them now has an arm, so a genuine fall-through to UNKNOWN can only be reached from OUTSIDE
       that range. It is still encodeable (the library's ceiling is IOTDATA_TLV_TYPE_MAX), which is
       the point: this is the frame a newer manager really would send. */
    const size_t flen = frame_of(frame, sizeof(frame), 0x1Fu, body, (uint8_t)sizeof(body));
    CHECK(flen > 0, "the fixture builds it");
    (void)iotdata_node_on_frame(&n, frame, flen, 3000u, NULL);
    CHECK(count_nd(0x1Fu, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_UNKNOWN) == 1, "the unhandled TLV is named, which it never was: a frame that arrives, decodes and is dropped used to look exactly like one never heard");
}

static void test_build_that_cannot(void) {
    printf("\na report that will not build, and a report the radio will not take -- two different records\n");
    iotdata_node_diagnostics_clear();
    tx_ok = false;
    tx_calls = 0;
    CHECK(!iotdata_node_report(&n, IOTDATA_NODE_TLV_VERSION), "a refused transmit is reported as failure");
    CHECK(tx_calls == 1, "the radio was asked");
    CHECK(count_nd(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_OK) == 1, "the BUILD succeeded");
    CHECK(count_nd(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_BB_ND_TRANSMIT, IOTDATA_NODE_BB_ND_NOSPACE) == 1, "and the TRANSMIT did not -- so the log separates the node's doing from the radio's, which `stat_reports` cannot");
    tx_ok = true;
}

static void test_settings_write(void) {
    printf("\na SETTINGS write: applied, committed, and then the same write again\n");
    iotdata_node_diagnostics_clear();

    uint8_t kv[16];
    iotdata_kvr_t k;
    iotdata_kvr_init(&k, kv, sizeof(kv));
    iotdata_kvr_add_u16(&k, IOTDATA_NODE_SETTINGS_STATION, 0x0111);
    CHECK(iotdata_node_settings_apply(&settings, kv, k.len), "the write changes something");
    CHECK(count_nds(IOTDATA_NODE_BB_NDS_APPLY) == 1, "and APPLY is recorded");
    {
        want_nds_event = (uint8_t)IOTDATA_NODE_BB_NDS_APPLY;
        size_t cursor = 0;
        uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
        char rec[BLACKBOX_LINE_MAX];
        while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
            if (!strncmp(rec, "NDS,", 4) && nds_matches(payload_of(rec))) {
                iotdata_node_bb_node_settings_t r;
                CHECK(nds_of(payload_of(rec), &r) && r.value == 0x0111, "with the VALUE it took, so a reader can see what this node's station became without asking it");
            }
    }

    /* THE SAME WRITE AGAIN, which is the trap §1.9 names: apply() answers "did anything CHANGE",
       so an identical frame returns false -- and false is not a failure. Two records, two meanings. */
    iotdata_node_diagnostics_clear();
    CHECK(!iotdata_node_settings_apply(&settings, kv, k.len), "an identical write changes nothing and says so");
    CHECK(count_nds(IOTDATA_NODE_BB_NDS_SAME) == 1, "and it is recorded as SAME rather than as a refusal -- the distinction a caller treating false as malformed gets wrong");
    CHECK(count_nds(IOTDATA_NODE_BB_NDS_REFUSED) == 0, "and nothing was refused");

    /* AND A PINNED ONE, which is the mechanism that is invisible when it is MISSING: an unpinned
       build is indistinguishable from a working pin until somebody else's frame moves your station. */
    iotdata_node_diagnostics_clear();
    iotdata_node_settings_pin(IOTDATA_NODE_SETTINGS_PIN_STATION);
    iotdata_kvr_init(&k, kv, sizeof(kv));
    iotdata_kvr_add_u16(&k, IOTDATA_NODE_SETTINGS_STATION, 0x0222);
    CHECK(!iotdata_node_settings_apply(&settings, kv, k.len), "a pinned station is not moved");
    CHECK(iotdata_node_settings_station(&settings) == 0x0111, "and keeps its value");
    want_nds_event = (uint8_t)IOTDATA_NODE_BB_NDS_REFUSED;
    CHECK(store_count("NDS", nds_matches) == 1, "AND THE REFUSAL IS RECORDED, which is the only way a working pin is visible from outside");
    {
        size_t cursor = 0;
        uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
        char rec[BLACKBOX_LINE_MAX];
        while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
            if (!strncmp(rec, "NDS,", 4) && nds_matches(payload_of(rec))) {
                iotdata_node_bb_node_settings_t r;
                CHECK(nds_of(payload_of(rec), &r) && r.result == IOTDATA_NODE_BB_ND_PINNED, "as PINNED and not as INVALID: refused on purpose is not refused as malformed");
            }
    }
}

static void test_commit(void) {
    printf("\na COMMIT, and a commit with nowhere to commit to\n");
    iotdata_node_diagnostics_clear();
    CHECK(!iotdata_node_settings_commit(&settings, NULL), "a node with no store cannot commit");
    CHECK(count_nds(IOTDATA_NODE_BB_NDS_COMMIT) == 1, "and the attempt is still recorded -- an APPLY with no COMMIT after it is a value the node will forget, which is the pair a reader looks for");
    want_nds_event = (uint8_t)IOTDATA_NODE_BB_NDS_COMMIT;
    size_t cursor = 0;
    uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
    char rec[BLACKBOX_LINE_MAX];
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        if (!strncmp(rec, "NDS,", 4) && nds_matches(payload_of(rec))) {
            iotdata_node_bb_node_settings_t r;
            CHECK(nds_of(payload_of(rec), &r) && r.result == IOTDATA_NODE_BB_ND_NOTREADY, "and it says the store was not there, rather than reading as a successful write");
        }
}

/* THE CONSOLE. Its dispatch is driven directly rather than through a device, because what is under
   test is the record and not the serial line -- iotdata_node_console_init() sets the table and the
   replies go wherever d_console_linux.h sends them, which here is stdout and is not asserted on. */
static void cmd_noop(const iotdata_node_console_emit_fn emit, const uint32_t now_ms, const int argc, char **const argv) {
    (void)emit;
    (void)now_ms;
    (void)argc;
    (void)argv;
}

static void test_console(void) {
    printf("\nthe CONSOLE: a verb that ran, and a verb that does not exist\n");
    iotdata_node_diagnostics_clear();
    static const iotdata_node_console_t table[] = { { "noop", cmd_noop, "does nothing, twice" } };
    iotdata_node_console_init(table, 1u);

    char line1[] = "noop one two";
    iotdata_node_console_dispatch(1000u, line1);
    char line2[] = "nosuchverb";
    iotdata_node_console_dispatch(1001u, line2);

    CHECK(store_count("NDC", NULL) == 2, "both the command and the typo are recorded");
    size_t cursor = 0;
    uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
    char rec[BLACKBOX_LINE_MAX];
    int ran = 0, unknown = 0;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        if (!strncmp(rec, "NDC,", 4)) {
            iotdata_node_bb_node_console_t c;
            if (ndc_of(payload_of(rec), &c)) {
                if (c.result == IOTDATA_NODE_BB_NDC_RAN && !strcmp(c.verb, "noop")) {
                    ran++;
                    CHECK(c.argc == 2, "the argument count is the words AFTER the verb");
                }
                if (c.result == IOTDATA_NODE_BB_NDC_UNKNOWN && !strcmp(c.verb, "nosuchverb"))
                    unknown++;
            }
        }
    CHECK(ran == 1, "the verb that ran is named, and the record says it ran");
    CHECK(unknown == 1, "AND SO IS THE TYPO -- a console nobody could drive is otherwise indistinguishable from a node ignoring its operator");
}

// ------------------------------------------------------------------------------------------------------------------------

// ------------------------------------------------------------------------------------------------------------------------

/* THE DUMP OVER THE AIR, which is a different path from `diag dump` to the console and is the one
 * the bench has to trust. Written to design the system tests, and it found two bugs before it had
 * an assertion in it -- see doc/node.md findings 37 and 38. Both are fixed; these are the
 * assertions that keep them fixed.
 *
 * WHY THIS IS THE SUBJECT THAT PAGES: a DIAGNOSTICS report carries whole CSV records, up to 160
 * bytes each, so two or three of them fill a frame. Every other subject on this node fits one. The
 * PARTIAL machinery has therefore never had a producer that genuinely needed it (finding: PARTIAL
 * had never sent a second chunk on any node), and this is it. */
static void test_dump_over_the_air(void) {
    printf("\nthe DUMP over the air: does the second frame carry the NEXT records, or the same ones again\n");
    node_begin();
    CHECK(iotdata_node_diagnostics_begin(0, true), "the recorder starts");
    iotdata_node_diagnostics_clear();

    /* ENOUGH RECORDS THAT THEY CANNOT FIT ONE FRAME, each one identifiable: the station field
       carries a serial number, so a repeated page is visible as a repeated set and not merely as
       the right count. */
    for (uint16_t i = 1; i <= 12u; i++)
        (void)iotdata_node_diagnostics_node(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_BB_ND_REPORT, i, 100u, IOTDATA_NODE_BB_ND_OK, 0u);

    uint8_t buf[200];
    /* ZEROED, AND IT HAS TO BE: iotdata_node_partial_begin() READS p->cursor and p->index (to tell
       a fresh report from a resumed one) before anything has written them. Every node in the tree
       keeps its partial in static storage so this is never visible there -- on the stack it is
       undefined behaviour, and it cost me the first run of this test. Finding 39. */
    iotdata_node_partial_t part = { 0 };
    iotdata_node_partial_begin(&part, 1u);

    /* PAGE ONE */
    const int len1 = iotdata_node_build_diagnostics(&n, buf, sizeof(buf), &part);
    CHECK(len1 > 0, "the first chunk builds");
    CHECK(part.chunk > 0, "and carries records");
    CHECK(part.more, "and says more remains -- 12 records of ~40 bytes cannot fit one frame, which is what makes this the subject that pages");
    const uint8_t chunk1 = part.chunk;
    const uint32_t cursor1 = part.cursor;
    CHECK(cursor1 != 0u, "THE BUILDER LEFT ITS RESUME POINT IN THE PARTIAL, which is the whole bug: a local cursor would be gone and the next page would start from the beginning");

    /* what was actually in it, by serial */
    bool seen1[16] = { false };
    int found1 = 0, data1 = 0;
    {
        size_t cur = 0;
        uint8_t key = 0;
        const uint8_t *val = NULL;
        uint8_t vlen = 0;
        while (iotdata_kvr_next(buf, (size_t)len1, &cur, &key, &val, &vlen))
            if (key == IOTDATA_NODE_DIAGNOSTICS_DATA) {
                data1++;
                iotdata_node_bb_node_t r;
                char line[BLACKBOX_LINE_MAX];
                const size_t cp = (vlen < sizeof(line) - 1u) ? vlen : sizeof(line) - 1u;
                memcpy(line, val, cp);
                line[cp] = 0;
                const char *const pay = payload_of(line);
                if (pay && nd_of(pay, &r) && r.station < 16u) {
                    seen1[r.station] = true;
                    found1++;
                }
            }
    }
    CHECK(data1 == (int)chunk1, "every record the chunk CLAIMS is a value in the frame -- the count on the wire and the keys in it are the same number");
    CHECK(found1 > 0, "and the ones this test put there decode as its own (a store also holds the node's lifecycle records, which are not ND)");

    /* PAGE TWO, the way the loop does it: advance the index, keep the partial. */
    iotdata_node_partial_sent(&part);
    const int len2 = iotdata_node_build_diagnostics(&n, buf, sizeof(buf), &part);
    CHECK(len2 > 0, "the second chunk builds");
    CHECK(part.index == chunk1, "and it is indexed after the first");

    int overlap = 0, fresh = 0;
    {
        size_t cur = 0;
        uint8_t key = 0;
        const uint8_t *val = NULL;
        uint8_t vlen = 0;
        while (iotdata_kvr_next(buf, (size_t)len2, &cur, &key, &val, &vlen))
            if (key == IOTDATA_NODE_DIAGNOSTICS_DATA) {
                iotdata_node_bb_node_t r;
                char line[BLACKBOX_LINE_MAX];
                const size_t cp = (vlen < sizeof(line) - 1u) ? vlen : sizeof(line) - 1u;
                memcpy(line, val, cp);
                line[cp] = 0;
                const char *const pay = payload_of(line);
                if (pay && nd_of(pay, &r) && r.station < 16u) {
                    if (seen1[r.station])
                        overlap++;
                    else
                        fresh++;
                }
            }
    }
    CHECK(overlap == 0, "AND IT CARRIES NONE OF THE FIRST PAGE'S RECORDS -- the assertion this whole group exists for: a local cursor sent the same records for ever while index and total on the wire claimed progress");
    CHECK(fresh > 0, "it carries records the first page did not");

    /* AND IT TERMINATES, which a repeating builder never does. */
    int pages = 2, guard = 0;
    while (part.more && guard++ < 20) {
        iotdata_node_partial_sent(&part);
        if (iotdata_node_build_diagnostics(&n, buf, sizeof(buf), &part) > 0)
            pages++;
    }
    CHECK(!part.more, "the dump ENDS: a drained store says so");
    CHECK(pages >= 2 && pages < 20, "in a handful of frames rather than for ever");
    CHECK(part.cursor == 0u, "and the resume point is cleared, so a later request starts the store again rather than resuming a dump nobody asked to continue");

    /* A RECORD AT ITS FULL WIDTH SURVIVES THE TRIP. The staging buffer was 128 bytes while a
       record can be 160, and blackbox_pull truncates silently -- it caps the copy, advances past
       the whole record and returns the short length. A truncated CSV line still parses, one field
       short, which is worse than losing it. */
    iotdata_node_diagnostics_clear();
    /* AN FRX AT FULL WIDTH is the record that proves it: 48 raw bytes become 96 hex characters,
       and with its fields the LINE passes 128 while staying inside the 160 the recorder allows.
       NDT cannot reach it (its value field is 64 bytes, so the RECORD truncates before the
       staging buffer ever would) -- which is itself the point: only the widest record type in the
       module can show this bug, and FRX is new as of yesterday. */
    uint8_t raw[IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX];
    for (size_t i = 0; i < sizeof(raw); i++)
        raw[i] = (uint8_t)(0xA0u + (i & 0x0Fu));
    (void)iotdata_node_diagnostics_frame_rx(0x537, 0x1234, -41, raw, sizeof(raw), IOTDATA_NODE_BB_FR_DECODED);
    part = (iotdata_node_partial_t){ 0 };
    iotdata_node_partial_begin(&part, 2u);
    const int len3 = iotdata_node_build_diagnostics(&n, buf, sizeof(buf), &part);
    CHECK(len3 > 0 && part.chunk == 1, "a near-maximum record is packed");
    {
        size_t cur = 0;
        uint8_t key = 0;
        const uint8_t *val = NULL;
        uint8_t vlen = 0;
        bool checked = false;
        while (iotdata_kvr_next(buf, (size_t)len3, &cur, &key, &val, &vlen))
            if (key == IOTDATA_NODE_DIAGNOSTICS_DATA) {
                char line[BLACKBOX_LINE_MAX];
                const size_t cp = (vlen < sizeof(line) - 1u) ? vlen : sizeof(line) - 1u;
                memcpy(line, val, cp);
                line[cp] = 0;
                iotdata_node_bb_frame_rx_t fr;
                const char *const pay = payload_of(line);
                if (pay && iotdata_node_blackbox_config_frame_rx.decode(&iotdata_node_blackbox_config_frame_rx, pay, strlen(pay), &fr) == 0) {
                    checked = true;
                    CHECK(strlen(line) > 128u, "the line really is wider than the old staging buffer -- otherwise this test proves nothing");
                    CHECK(fr.rawlen == sizeof(raw), "AND THE WHOLE FRAME ARRIVES: rawlen is what went in, not what fitted a 128-byte buffer");
                    CHECK(!memcmp(fr.raw, raw, sizeof(raw)), "byte for byte, including the last one -- a truncated hex line still PARSES, one byte short, which is the failure nobody would have noticed");
                    CHECK(fr.rssi_dbm == -41, "and the fields after the hex are still there at all");
                }
            }
        CHECK(checked, "and the wide record decoded at the far end");
    }
}

// ------------------------------------------------------------------------------------------------------------------------

/* CAN A DUMP OUTRUN ITSELF? The question yesterday's instrumentation created, and the reason to ask
 * it on a host rather than at the bench.
 *
 * A real node does not call the builder: it calls iotdata_node_report_paged(), which now records an
 * ND BUILD and an ND TRANSMIT every time it runs -- and an app's radio seam records an FTX on top.
 * So every frame of a dump WRITES RECORDS INTO THE STORE IT IS DRAINING. If a page carries fewer
 * records than sending it costs, the store grows faster than the dump empties it and the dump never
 * ends: a node that answers one request with an unbounded stream of frames, which on a shared
 * channel is the worst failure in the system.
 *
 * The margin is arithmetic -- records per frame against records per frame sent -- and it is thin
 * enough that it has to be measured rather than reasoned about. */
static void test_dump_cannot_outrun_itself(void) {
    printf("\na dump drains a store that it is also WRITING TO: does it still end\n");
    node_begin();
    CHECK(iotdata_node_diagnostics_begin(0, true), "the recorder starts");
    iotdata_node_diagnostics_clear();
    tx_ok = true;

    for (uint16_t i = 1; i <= 40u; i++)
        (void)iotdata_node_diagnostics_node(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_BB_ND_REPORT, i, 100u, IOTDATA_NODE_BB_ND_OK, 0u);
    blackbox_status_t before = { 0 };
    (void)blackbox_status(iotdata_node_diagnostics_handle(), &before);

    /* THE LOOP A NODE ACTUALLY RUNS, instrumentation and all. */
    iotdata_node_partial_t part = { 0 };
    int frames = 0;
    const int ceiling = 400;
    do {
        if (!iotdata_node_report_paged(&n, IOTDATA_NODE_TLV_DIAGNOSTICS, NULL, 0, &part))
            break;
        frames++;
    } while (part.more && frames < ceiling);

    blackbox_status_t after = { 0 };
    (void)blackbox_status(iotdata_node_diagnostics_handle(), &after);
    printf("     %u records in, %d frames out, %u records left in the store\n", (unsigned)before.count, frames, (unsigned)after.count);
    CHECK(frames < ceiling,
          "THE DUMP ENDS. If this fails, one request produces frames for ever: every page records its own BUILD and TRANSMIT into the store it is reading, and a page that carries fewer records than sending it costs never catches up");
    CHECK(!part.more, "and it ends by running out of records, not by hitting the test's ceiling");
    CHECK(frames > 1, "having actually paged -- 40 records do not fit one frame");

    /* AND THE MARGIN, WHICH IS THE REAL ASSERTION. A pull is a WALK and not a drain: the records
       stay, the cursor moves, and the dump ends when the cursor catches the write head. So what
       decides whether it ends is arithmetic -- records read per frame against records WRITTEN per
       frame -- and measuring it is the only way to know how much room there is.
         measured 2026-12-04: 2 records written per frame (one ND BUILD, one ND TRANSMIT) against
         7 or 8 read. A margin of about 3:1.
       THE BENCH WILL BE TIGHTER THAN THIS, and by a knowable amount: the relay's radio seam adds an
       FTX per frame sent (3 written), and on a live site its FRX records every frame it HEARS. A
       site busy enough to put four or five frames in the air during each frame of a dump takes the
       margin to zero, and then one `ctrl diag dump` answers with an unbounded stream on a shared
       channel -- the worst failure mode in the system.
       So: bound the cost here, and mitigate at the bench with `diag filter exclude FRX` before a
       dump. The durable fix is a dump bounded to a SNAPSHOT of the write head taken when it starts,
       which is finding 40 and is Matt's call. */
    const unsigned written = (after.count > before.count) ? (unsigned)(after.count - before.count) : 0u;
    CHECK(written <= (unsigned)(2 * frames), "each frame of a dump costs TWO records and no more -- if a third appears, the margin is measured again before anything dumps on a live site");
    CHECK(written > 0u, "and it does cost records: a dump that recorded nothing about itself would be the surprising answer here, not a safe one");
}

// ------------------------------------------------------------------------------------------------------------------------

/* A DUMP MUST NOT CHASE A WRITE HEAD IT IS ITSELF MOVING (I.11).
 *
 * A pull is a WALK, not a drain: the records stay and the cursor advances until it catches the
 * write head. And a dump WRITES -- an ND BUILD and an ND TRANSMIT per frame, plus an FTX at a
 * radio seam -- so whether a dump ENDS is arithmetic: records read per frame against records
 * written per frame. Measured on relay f1b 2026-12-07, with I.21 fixed so every frame was
 * correctly sized and nothing else could be blamed: one `report diagnostics` against a 946-record
 * backlog took `reports` 458 -> 880 and the store 2055 -> 2931 in forty-five seconds. **The dump
 * lost ground two to one and did not stop until the node was rebooted.** A node in that state
 * answers nothing else, so from outside it is indistinguishable from a dead one.
 *
 * WHY THE EXISTING TERMINATION ASSERTION DID NOT CATCH IT, which is the part worth keeping: the
 * test above drives the builder DIRECTLY, and the builder writes nothing -- the ND pair comes from
 * iotdata_node_report_paged, one layer up. So on the host the walk had no write load at all and
 * `pages < 20` passed with room to spare. The bug lives in the ratio, so the test has to supply
 * the other side of it: this one inserts records BETWEEN pages, faster than a page can read them.
 *
 * TWO ASSERTIONS, AND THE SECOND IS THE ONE THAT CANNOT PASS BY ACCIDENT. That it terminates is
 * necessary; that it carries NOT ONE of the records written after it began is what "a dump reports
 * what was there when it was asked" actually means, and nothing but a snapshot produces it. */
static void test_dump_is_bounded_by_what_was_there(void) {
    printf("\nthe dump is bounded by what was in the store when it was ASKED, not by catching a head it moves itself\n");
    node_begin();
    CHECK(iotdata_node_diagnostics_begin(0, true), "the recorder starts");
    iotdata_node_diagnostics_clear();

    /* THE RECORDS THAT EXIST WHEN IT IS ASKED: stations 1..12, so each is identifiable by serial
       and the ones written later are unmistakably not these. */
    /* PER_PAGE IS DELIBERATELY ABOVE WHAT A PAGE READS (a 200-byte frame carries about five of
       these), so the margin is NEGATIVE and an unbounded walk cannot terminate at all -- which is
       what makes `pages < GUARD` below a real assertion rather than a formality. */
    enum {
        BEFORE = 12u,
        PER_PAGE = 8u,
        GUARD = 40
    };
    for (uint16_t i = 1; i <= BEFORE; i++)
        (void)iotdata_node_diagnostics_node(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_BB_ND_REPORT, i, 100u, IOTDATA_NODE_BB_ND_OK, 0u);
    const uint32_t snapshot = iotdata_node_diagnostics_budget();
    CHECK(snapshot == BEFORE, "the store holds exactly what this test put in it, and the budget is that number");

    uint8_t buf[200];
    iotdata_node_partial_t part = { 0 };
    iotdata_node_partial_begin(&part, 7u);

    int pages = 0, carried = 0, from_before = 0, from_after = 0;
    uint16_t next_late = 100u; /* the late records' serials start well clear of 1..12 */
    do {
        if (pages > 0)
            iotdata_node_partial_sent(&part);
        const int len = iotdata_node_build_diagnostics(&n, buf, sizeof(buf), &part);
        if (len <= 0)
            break;
        pages++;
        size_t cur = 0;
        uint8_t key = 0;
        const uint8_t *val = NULL;
        uint8_t vlen = 0;
        while (iotdata_kvr_next(buf, (size_t)len, &cur, &key, &val, &vlen))
            if (key == IOTDATA_NODE_DIAGNOSTICS_DATA) {
                carried++;
                iotdata_node_bb_node_t r;
                char line[BLACKBOX_LINE_MAX];
                const size_t cp = (vlen < sizeof(line) - 1u) ? vlen : sizeof(line) - 1u;
                memcpy(line, val, cp);
                line[cp] = 0;
                const char *const pay = payload_of(line);
                if (pay && nd_of(pay, &r)) {
                    if (r.station >= 1u && r.station <= BEFORE)
                        from_before++;
                    else if (r.station >= 100u)
                        from_after++;
                }
            }
        /* WHAT A DUMP COSTS, supplied here because the host builder does not pay it: four records
           written for every page read, which is the negative margin a busy site has and the bench
           measured. The old walk could not end under this for ANY store size. */
        for (uint16_t k = 0; k < PER_PAGE; k++)
            (void)iotdata_node_diagnostics_node(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_BB_ND_BUILD, next_late++, 40u, IOTDATA_NODE_BB_ND_OK, 0u);
    } while (part.more && pages < GUARD);

    CHECK(!part.more, "IT ENDS, while being written to faster than it can read -- the old walk could not, for any store size");
    CHECK(pages < GUARD, "in a handful of frames and not against the guard");
    CHECK(part.cursor == 0u && part.bound == 0u, "and both halves of the resume point are cleared together, so the next request is a new walk rather than half of this one");
    CHECK(carried == (int)snapshot, "it carried EXACTLY the snapshot: every record that was there, once");
    CHECK(from_before == (int)BEFORE, "all twelve of the records that existed when it was asked");
    CHECK(from_after == 0, "AND NOT ONE OF THE RECORDS WRITTEN AFTER IT BEGAN -- which is what 'a dump reports what was there when it was asked' means, and nothing but a snapshot produces it");
    printf("     %d page(s), %d record(s) carried, %d written underneath it\n", pages, carried, (int)(next_late - 100u));

    /* AND THE RECORDS IT DECLINED ARE NOT LOST, because a pull removes nothing: the next walk
       starts from the oldest and finds them. This is the half that makes the bound safe rather
       than merely terminating. */
    const uint32_t second = iotdata_node_diagnostics_budget();
    CHECK(second > snapshot, "the store still holds the late records, so a later dump reads them");
    part = (iotdata_node_partial_t){ 0 };
    iotdata_node_partial_begin(&part, 8u);
    const int len2 = iotdata_node_build_diagnostics(&n, buf, sizeof(buf), &part);
    int late_now = 0;
    size_t cur2 = 0;
    uint8_t k2 = 0, vl2 = 0;
    const uint8_t *v2 = NULL;
    while (len2 > 0 && iotdata_kvr_next(buf, (size_t)len2, &cur2, &k2, &v2, &vl2))
        if (k2 == IOTDATA_NODE_DIAGNOSTICS_DATA) {
            iotdata_node_bb_node_t r;
            char line[BLACKBOX_LINE_MAX];
            const size_t cp = (vl2 < sizeof(line) - 1u) ? vl2 : sizeof(line) - 1u;
            memcpy(line, v2, cp);
            line[cp] = 0;
            const char *const pay = payload_of(line);
            if (pay && nd_of(pay, &r) && r.station >= 100u)
                late_now++;
        }
    CHECK(len2 > 0 && part.more, "a second dump begins and pages, the store being bigger than before");
    CHECK(late_now == 0, "and it starts at the OLDEST record, not where the first dump stopped: a walk is not a drain, and that is unchanged");
}

/* THE RECORD A FRAME COULD NOT HOLD IS PUT BACK, and the platform's builder did not do it.
 *
 * All three layers build this report -- the platform runtime, relay_node.h, iotdata_gateway_node.h,
 * which is I.10 -- and the relay's and the gateway's copies both keep a `prev` and rewind the
 * cursor when a record will not fit the frame. The platform's did not: it broke out of the loop
 * with the cursor already advanced past the record it had read and could not pack, under a comment
 * saying that record "waits for the next request". It did not wait; it was LOST, one per frame
 * boundary, silently. Found by reading the three side by side while bounding the walk.
 *
 * THE ARITHMETIC IS THE ASSERTION: twelve records in, and twelve must come out across however many
 * frames it takes. Pre-fix this file's own paging test passed while losing one per boundary,
 * because it only ever asserted that page two carried DIFFERENT records from page one. */
static void test_a_record_that_does_not_fit_is_put_back(void) {
    printf("\na record a frame could not hold is PUT BACK, not stepped over\n");
    node_begin();
    CHECK(iotdata_node_diagnostics_begin(0, true), "the recorder starts");
    iotdata_node_diagnostics_clear();

    enum {
        N = 12u,
        GUARD = 40
    };
    for (uint16_t i = 1; i <= N; i++)
        (void)iotdata_node_diagnostics_node(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_BB_ND_REPORT, i, 100u, IOTDATA_NODE_BB_ND_OK, 0u);
    CHECK(iotdata_node_diagnostics_budget() == N, "twelve records, and nothing else");

    /* A FRAME SMALL ENOUGH TO PAGE SEVERAL TIMES, so there are several boundaries to lose a record
       at: the more boundaries, the louder the defect. */
    uint8_t buf[72];
    iotdata_node_partial_t part = { 0 };
    iotdata_node_partial_begin(&part, 9u);
    bool seen[N + 1];
    memset(seen, 0, sizeof(seen));
    int pages = 0, carried = 0, dupes = 0;
    do {
        if (pages > 0)
            iotdata_node_partial_sent(&part);
        const int len = iotdata_node_build_diagnostics(&n, buf, sizeof(buf), &part);
        if (len <= 0)
            break;
        pages++;
        size_t cur = 0;
        uint8_t key = 0, vlen = 0;
        const uint8_t *val = NULL;
        while (iotdata_kvr_next(buf, (size_t)len, &cur, &key, &val, &vlen))
            if (key == IOTDATA_NODE_DIAGNOSTICS_DATA) {
                carried++;
                iotdata_node_bb_node_t r;
                char line[BLACKBOX_LINE_MAX];
                const size_t cp = (vlen < sizeof(line) - 1u) ? vlen : sizeof(line) - 1u;
                memcpy(line, val, cp);
                line[cp] = 0;
                const char *const pay = payload_of(line);
                if (pay && nd_of(pay, &r) && r.station >= 1u && r.station <= N) {
                    if (seen[r.station])
                        dupes++;
                    seen[r.station] = true;
                }
            }
    } while (part.more && pages < GUARD);

    int missing = 0;
    for (uint16_t i = 1; i <= N; i++)
        if (!seen[i])
            missing++;
    CHECK(pages > 2, "the dump took several frames, so there were several boundaries to lose a record at");
    CHECK(carried == (int)N, "EVERY RECORD CAME OUT: twelve in, twelve across the frames");
    CHECK(missing == 0, "and none went missing at a frame boundary -- pre-fix the platform's builder stepped PAST the record it could not pack, one per boundary");
    CHECK(dupes == 0, "and none came out twice, which is the other way a rewind goes wrong");
    printf("     %d page(s), %d of %d record(s), %d missing, %d repeated\n", pages, carried, (int)N, missing, dupes);
}

int main(void) {
    printf("test_node_diagnostics_instrument: does driving the node actually record anything\n");

    /* THE ORDER GUARD, both halves. The compile-time half is the #error in
       iotdata_node_diagnostics_node.h, which fires if this file's includes are ever reordered; this
       is the half that catches the subtler version -- the module included early enough to compile
       but some header having defined its own fallback first anyway. */
#ifdef _IOTDATA_NODE_DIAG_DEFAULTED
    CHECK(false, "a node header compiled its NO-OP fallback: the instrumentation in it is absent and this suite would pass for the wrong reason");
#endif
    CHECK(iotdata_node_diagnostics_begin(0, true), "the recorder starts");
    CHECK(iotdata_node_diagnostics_ready(), "and is ready");
    node_begin();

    test_request_answered();
    test_request_for_something_unanswerable();
    test_request_for_a_subsystem_with_no_action();
    test_a_tlv_that_cannot_be_received();
    test_a_tlv_with_no_handler();
    test_build_that_cannot();
    test_settings_write();
    test_commit();
    test_console();
    test_dump_over_the_air();
    test_dump_is_bounded_by_what_was_there();
    test_a_record_that_does_not_fit_is_put_back();
    test_dump_cannot_outrun_itself();

    printf("\n%s\n", fails == 0 ? "all ok" : "FAILURES");
    return fails == 0 ? 0 : 1;
}
