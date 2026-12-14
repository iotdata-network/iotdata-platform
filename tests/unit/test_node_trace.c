/* THE DECODED FRAME TRACE (iotdata_node_trace.h), validated against frames built by the encoders.
 *
 * WHY THIS SUITE IS NOT OPTIONAL. A trace is an INSTRUMENT, and friction P.11 is about exactly this:
 * validate the instrument against a known input before believing what it says about an unknown one.
 * A trace that mislabels a range as a chunk run, or prints chunk numbers off by one, does not fail
 * -- it sends whoever is reading it after the wrong thing for an afternoon. That has already cost
 * this project a day more than once, and here it would do so while wearing the uniform of evidence.
 *
 * SO EVERY CASE BUILDS ITS FRAME WITH THE LIBRARY'S OWN ENCODER and then asserts what the line says
 * about it. The input is known exactly, so the output can be asserted exactly -- and a change to
 * the wire format breaks this suite rather than silently changing what the trace claims.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata.h"
#include "iotdata_mesh.h"
#include "iotdata_variant.h"
#include "iotdata_node.h"
#include "iotdata_node_trace.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define ID_A 0x0010A5u

/* THE LINE THE TRACE LAST EMITTED, captured rather than printed: what this suite asserts on IS the
   operator-visible text, because that text is the whole product of the module. */
static char last[256];
static unsigned emitted = 0u;
static void capture(const char *const line) {
    (void)snprintf(last, sizeof(last), "%s", line);
    emitted++;
}

/* A FRAME CARRYING ONE CONTENT TLV, built the way a node builds one. */
static size_t frame_with_content(uint8_t *const frame, const size_t size, const uint8_t *const val, const size_t vlen, const uint16_t station, const uint16_t sequence) {
    iotdata_encoder_t enc;
    size_t len = 0u;
    if (iotdata_encode_begin(&enc, frame, size, 0, station, sequence) != IOTDATA_OK)
        return 0u;
    if (iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_CONTENT, val, (uint8_t)vlen) != IOTDATA_OK)
        return 0u;
    if (iotdata_encode_end(&enc, &len) != IOTDATA_OK)
        return 0u;
    return len;
}

/* ---- 1. OFF BY DEFAULT, which is a property and not an accident -------------------------- */
static void test_off_by_default(void) {
    printf("\n1. a trace nobody asked for\n");
    emitted = 0u;
    uint8_t val[IOTDATA_CONTENT_CHUNKS_SIZE];
    const size_t vlen = iotdata_content_chunks_begin(val, sizeof(val), 3u, ID_A);
    uint8_t frame[240];
    const size_t len = frame_with_content(frame, sizeof(frame), val, vlen, 0x57Du, 42u);
    CHECK(len > 0u, "a frame is built");

    CHECK(!iotdata_node_trace_enabled(), "the trace starts off");
    iotdata_node_trace_frame(capture, false, 0x57Du, 42u, -70, frame, len);
    CHECK(emitted == 0u, "and emits NOTHING until it is asked to -- a diagnostic that printed by default would be a cost every node paid for ever");
    CHECK(iotdata_node_trace_lines() == 0u, "and counts nothing");
}

/* ---- 2. A RANGES ASK, which is half of every exchange ------------------------------------ */
static void test_a_ranges_ask(void) {
    printf("\n2. an ask, as a reader sees it\n");
    iotdata_node_trace_set(true);
    emitted = 0u;

    /* CHUNKS 6 THROUGH 29, which is what a requester holding 192 bytes of a kilobyte asks for --
       the exact case this module was built to make legible. */
    uint8_t val[64];
    const iotdata_content_range_t r = { .start = 6u, .count = 24u };
    const size_t vlen = iotdata_content_ranges_encode(val, sizeof(val), 5u, ID_A, 4u, &r, 1u);
    CHECK(vlen > 0u, "an ask is encoded");
    uint8_t frame[240];
    const size_t len = frame_with_content(frame, sizeof(frame), val, vlen, 0x57Du, 7u);

    iotdata_node_trace_frame(capture, true, 0x57Du, 7u, 0, frame, len);
    CHECK(emitted == 1u, "one frame, one line");
    CHECK(strstr(last, "TX") != NULL, "the direction is stated");
    CHECK(strstr(last, "57D") != NULL, "and the station");
    CHECK(strstr(last, "RANGES") != NULL, "and that it is an ask");
    CHECK(strstr(last, "0010a5") != NULL || strstr(last, "0010A5") != NULL, "naming the object");
    CHECK(strstr(last, "t5") != NULL, "and the ATTEMPT TAG, which is what pairs an ask with the answer that comes back");
    CHECK(strstr(last, "want[6-29]") != NULL, "and the range in CHUNK numbers, inclusive at both ends");
    CHECK(strstr(last, "max4") != NULL, "and the frame ceiling, which decides how much of it may come back at once");
}

/* ---- 3. A CHUNKS ANSWER, the other half --------------------------------------------------- */
static void test_a_chunks_answer(void) {
    printf("\n3. an answer\n");
    iotdata_node_trace_set(true);
    emitted = 0u;

    static uint8_t payload[32 * 6];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)i;
    uint8_t val[240];
    const size_t at = iotdata_content_chunks_begin(val, sizeof(val), 5u, ID_A);
    /* `run_put` RETURNS THE INCREMENT AND NOT THE NEW TOTAL, which this test got wrong first time
       and is worth a line: `vlen = run_put(...)` builds a value four bytes short -- the header's
       worth -- which is malformed, decodes as zero runs, and therefore reads as a NAK. The trace
       reported that faithfully, so the bug was mine and the instrument was right. Accumulate. */
    const size_t put = iotdata_content_chunks_run_put(val, sizeof(val), at, 6u, 6u, payload, sizeof(payload));
    const size_t vlen = (put > 0u) ? at + put : 0u;
    CHECK(vlen > 0u, "an answer of six chunks from chunk six is encoded");
    CHECK(iotdata_content_chunks_valid(val, vlen), "and it is a VALID chunks value -- asserted here so a malformed fixture cannot masquerade as a trace fault");

    uint8_t frame[240];
    const size_t len = frame_with_content(frame, sizeof(frame), val, vlen, 0x001u, IOTDATA_SEQUENCE_DOWN);
    iotdata_node_trace_frame(capture, false, 0x001u, IOTDATA_SEQUENCE_DOWN, -42, frame, len);

    CHECK(strstr(last, "RX") != NULL, "it is a reception");
    CHECK(strstr(last, "-42dBm") != NULL, "with the margin it was heard at, which is the first thing to look at when frames stop landing");
    CHECK(strstr(last, "CHUNKS") != NULL, "it is an answer");
    CHECK(strstr(last, "t5") != NULL, "answering attempt five -- the SAME tag as the ask above, which is the pairing a reader traces");
    CHECK(strstr(last, "[6-11]") != NULL, "and it carries chunks six to eleven");
    CHECK(strstr(last, "6 chunk(s)") != NULL, "six of them");
    CHECK(strstr(last, "1 run(s)") != NULL, "in one run");
}

/* ---- 4. A NAK, which must not read as a fault -------------------------------------------- */
static void test_a_nak_is_named(void) {
    printf("\n4. an empty answer is a NAK, not a malformed frame\n");
    iotdata_node_trace_set(true);

    uint8_t val[IOTDATA_CONTENT_CHUNKS_SIZE];
    const size_t vlen = iotdata_content_chunks_begin(val, sizeof(val), 9u, ID_A);
    CHECK(vlen == (size_t)IOTDATA_CONTENT_CHUNKS_SIZE, "the header alone is the whole value");
    uint8_t frame[240];
    const size_t len = frame_with_content(frame, sizeof(frame), val, vlen, 0x001u, IOTDATA_SEQUENCE_DOWN);
    iotdata_node_trace_frame(capture, false, 0x001u, IOTDATA_SEQUENCE_DOWN, -50, frame, len);

    /* I.56. A line reading "0 run(s)" would have a reader hunting a truncation that never happened;
       the holder said something definite and the trace has to say which. */
    CHECK(strstr(last, "NAK") != NULL, "it is reported as a NAK");
    CHECK(strstr(last, "none of it") != NULL, "in words, so nobody has to remember what an empty CHUNKS means");
    CHECK(strstr(last, "run(s)") == NULL, "and NOT as a count of zero runs, which would read as a damaged frame");
}

/* ---- 5. WHAT IT DOES WITH RUBBISH, because that is what a bad radio delivers -------------- */
static void test_rubbish(void) {
    printf("\n5. frames that are not frames\n");
    iotdata_node_trace_set(true);
    emitted = 0u;

    /* A RUNT IS IGNORED ENTIRELY: below the minimum packet size there is no header to report, and a
       line claiming a station read out of noise would be worse than silence. */
    uint8_t runt[IOTDATA_MIN_PACKET_SIZE];
    memset(runt, 0xFF, sizeof(runt));
    iotdata_node_trace_frame(capture, false, 0u, 0u, -20, runt, sizeof(runt) - 1u);
    CHECK(emitted == 0u, "a runt one byte below the minimum frame size produces no line at all");

    /* BUT A FULL-LENGTH FRAME THAT WILL NOT DECODE IS REPORTED, and this is the case that matters
       on a saturated receiver: corruption that still arrives at full length is exactly what an
       overdriven front end produces, and a trace that quietly skipped it would hide the finding. */
    uint8_t junk[64];
    memset(junk, 0xA5, sizeof(junk));
    iotdata_node_trace_frame(capture, false, 0x57Du, 1u, -10, junk, sizeof(junk));
    CHECK(emitted == 1u, "a full-length undecodable frame DOES produce a line");
    CHECK(strstr(last, "UNDECODABLE") != NULL, "and it is named as undecodable");

    iotdata_node_trace_set(false);
    emitted = 0u;
    iotdata_node_trace_frame(capture, false, 0x57Du, 1u, -10, junk, sizeof(junk));
    CHECK(emitted == 0u, "and turning it off turns it off");
}

/* ---- 6. A MESH FRAME IS NOT CORRUPTION ---------------------------------------------------
 *
 * THIS SECTION EXISTS BECAUSE THE INSTRUMENT FAILED THIS WAY FOR REAL. On its first live run the
 * trace reported nine consecutive beacons as UNDECODABLE and sent me hunting a radio fault for
 * twenty minutes; the air was perfectly healthy and every one of those frames was a routine mesh
 * beacon the TLV decoder is not supposed to read.
 *
 * It also guards the include: the naming sits behind `#ifdef IOTDATA_MESH_H`, so a translation unit
 * that forgets iotdata_mesh.h would go back to calling beacons corrupt -- SILENTLY, and only on
 * live traffic, which is the one place nobody is checking. Here it fails a test instead. */
static void test_a_beacon_is_not_corruption(void) {
    printf("\n6. a mesh beacon is named, not condemned\n");
    iotdata_node_trace_set(true);
    emitted = 0u;

    uint8_t frame[32];
    const iotdata_mesh_beacon_t b = { .gateway_id = 0x001u, .generation = 1u, .cost = 1u, .flags = 0u };
    const int n = iotdata_mesh_pack_beacon(frame, (int)sizeof(frame), &b);
    CHECK(n > 0, "a beacon is packed");

    iotdata_node_trace_frame(capture, false, 0x001u, 0x137u, -27, frame, (size_t)n);
    CHECK(emitted == 1u, "and it produces a line");
    CHECK(strstr(last, "mesh BEACON") != NULL, "named as the mesh beacon it is");
    CHECK(strstr(last, "UNDECODABLE") == NULL, "and NEVER as undecodable -- the decoder is not meant to read it");
}

/* ---- 7. WHO THE STATION FIELD MEANS ------------------------------------------------------
 *
 * The protocol has no destination field: `sequence == 0xFFFF` inverts the station field from sender
 * to addressee instead (iotdata.h). A trace that printed the number without saying which reading
 * applies invites exactly one wrong conclusion -- "sensor2 received a frame FROM 153" when 153 is
 * sensor2 itself and the frame was addressed TO it. Pinned here so the words cannot drift. */
static void test_from_versus_for(void) {
    printf("\n7. a station id means sender or addressee, and the line says which\n");
    iotdata_node_trace_set(true);

    uint8_t junk[64];
    memset(junk, 0xA5, sizeof(junk));

    /* AN ORDINARY FRAME: the station SENT it. */
    iotdata_node_trace_frame(capture, false, 0x001u, 385u, -23, junk, sizeof(junk));
    CHECK(strstr(last, "from 001/385") != NULL, "an ordinary frame is 'from' its station, with its sequence");

    /* A DOWN FRAME: the station is who it is FOR, and the sequence is a marker, not a sequence. */
    iotdata_node_trace_frame(capture, false, 0x153u, (uint16_t)IOTDATA_SEQUENCE_DOWN, -22, junk, sizeof(junk));
    CHECK(strstr(last, "for 153") != NULL, "a down frame is 'for' the station in its header");
    CHECK(strstr(last, "65535") == NULL, "and the all-ones marker is NOT printed as though it were a sequence");

    /* BROADCAST DOWN: addressed to everybody. */
    iotdata_node_trace_frame(capture, false, (uint16_t)IOTDATA_STATION_BROADCAST, (uint16_t)IOTDATA_SEQUENCE_DOWN, -21, junk, sizeof(junk));
    CHECK(strstr(last, "for ALL") != NULL, "a broadcast down frame is 'for ALL' rather than station FFF");

    /* AND OUR OWN TRANSMIT reads as the station we sent AS, never 'from'. */
    iotdata_node_trace_frame(capture, true, 0x153u, 48396u, 0, junk, sizeof(junk));
    CHECK(strstr(last, "as 153/48396") != NULL, "a transmit is 'as' our own station");
    CHECK(strstr(last, "from") == NULL, "and never 'from', which would read as though we had received it");
}

int main(void) {
    printf("test_node_trace: one decoded line per frame\n");
    test_off_by_default();
    test_a_ranges_ask();
    test_a_chunks_answer();
    test_a_nak_is_named();
    test_rubbish();
    test_a_beacon_is_not_corruption();
    test_from_versus_for();
    iotdata_node_trace_set(false);
    if (fails) {
        printf("\nFAILED (%d)\n", fails);
        return 1;
    }
    printf("\nall ok\n");
    return 0;
}
