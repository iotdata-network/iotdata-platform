// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_diagnostics_burst.c - THE BURST SENDER: does it emit what it said it would, when it
// said it would, and is what it emits a frame the far end can actually count?
//
// WHY THIS SUITE IS NOT OPTIONAL. The burst is the SENDER half of every assertion the radio-layer
// suite will make (iotdata-testing/doc/radio.md). A radio test says "twenty frames went out and
// eighteen arrived"; if the sender actually emitted seventeen, or emitted twenty back to back when
// it was asked for 500ms spacing, then every number the suite reports is a measurement of the wrong
// thing -- and it would report it in the uniform of evidence. This project has paid for an
// unvalidated instrument twice in one week (P.11, P.56): a build knob that set a CMake cache entry
// nothing read, and a trace that called routine mesh beacons corruption.
//
// SO THE RADIO IS A FAKE THAT RECORDS. Every assertion here is of the form "the module says it did
// X and the bytes handed to the transmitter are X" -- never the module's own counters alone, which
// is the failure mode (a sender that lies about its denominator looks exactly like a lossy link).
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* THE INCLUDE ORDER IS THE DEPENDENCY, exactly as it is in every other suite here: the recorder's
   CONTROL hook names iotdata_node_control_result_t, and control in turn reads STATUS's scope
   vocabulary. This is test_node_diagnostics.c's own chain, which is the shortest one that compiles
   iotdata_node_diagnostics.h at all. */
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

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define STATION_US   0x153u
#define STATION_THEM 0x0F1u

// ------------------------------------------------------------------------------------------------------------------------
// THE FAKE RADIO. It keeps every frame it was handed, because what this suite asserts is the BYTES
// and not the counters -- see the header note.
// ------------------------------------------------------------------------------------------------------------------------

#define RADIO_MAX    64
static struct {
    uint8_t frame[RADIO_MAX][IOTDATA_MAX_PACKET_SIZE];
    size_t len[RADIO_MAX];
    unsigned count;
    bool accept; /* false makes the radio REFUSE, which is a state a real one is often in */
} radio;

static bool radio_take(const uint8_t *const raw, const size_t len) {
    if (!radio.accept)
        return false;
    if (radio.count < RADIO_MAX) {
        memcpy(radio.frame[radio.count], raw, len > IOTDATA_MAX_PACKET_SIZE ? IOTDATA_MAX_PACKET_SIZE : len);
        radio.len[radio.count] = len;
    }
    radio.count++;
    return true;
}

static void radio_reset(const bool accept) {
    memset(&radio, 0, sizeof(radio));
    radio.accept = accept;
    iotdata_node_diagnostics_inject_set(radio_take);
    iotdata_node_diagnostics_station_set(STATION_US);
    iotdata_node_diagnostics_burst_stop();
}

/* Drive the tick as a real loop would: many passes, a millisecond apart, so the module's own clock
   arithmetic is what decides when a frame goes out -- never the test's call count. */
static void run_ms(const uint32_t from_ms, const uint32_t to_ms) {
    for (uint32_t t = from_ms; t <= to_ms; t++)
        _iotdata_node_diagnostics_burst_tick(t);
}

// ------------------------------------------------------------------------------------------------------------------------

/* FIRST, AND IT HAS TO BE: "idle" is a BOOT state, and every other test in this file arms
   something. Asserting it at the end would be asserting it in the one place it is not true -- which
   is how the first draft of this file failed, correctly. */
static void test_idle_before_anything(void) {
    printf("\nwhat a bare report says before anything has ever been armed\n");
    char line[160];
    (void)iotdata_node_diagnostics_burst_str(line, sizeof(line));
    CHECK(strcmp(line, "burst: idle") == 0, "a burst nothing has armed reports idle, not a row of zeroes");
}

static void test_it_refuses_what_it_cannot_do(void) {
    printf("\nit refuses an impossible burst BY NAME, rather than arming a broken one\n");
    radio_reset(true);

    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 0u, 10u, 100u, 0u) != NULL, "a zero size is refused");
    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 300u, 10u, 100u, 0u) != NULL, "a size past the protocol's own maximum is refused");
    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 64u, 0u, 100u, 0u) != NULL, "a zero count is refused");
    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 64u, 5000u, 100u, 0u) != NULL, "a count past the cap is refused");
    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 64u, 10u, 65000u, 0u) != NULL,
          "a gap past the cap is refused -- 65000 fits a u16 and still exceeds 60000, which is why the cap is below the type's own ceiling");
    CHECK(!iotdata_node_diagnostics_burst_running(), "and NONE of those armed anything");
    CHECK(radio.count == 0u, "and nothing reached the radio");

    /* THE REFUSAL THAT MATTERS MOST: a frame probe names its sender in its payload, because a DOWN
       frame's header station is the ADDRESSEE. A build that never registered its own station would
       otherwise transmit a thousand probes claiming to be station 0x000 -- a wrong answer wearing
       the shape of an answer, which is the exact failure this project keeps paying for. */
    iotdata_node_diagnostics_station_set(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET);
    CHECK(iotdata_node_diagnostics_burst_arm(STATION_THEM, 64u, 4u, 100u, 0u) != NULL, "a FRAME burst from a build that never registered its station is REFUSED");
    iotdata_node_diagnostics_station_set(STATION_US);
    CHECK(iotdata_node_diagnostics_burst_arm(STATION_THEM, 64u, 4u, 100u, 0u) == NULL, "and arms once the station is known -- so it was the station and not the size");
}

static void test_the_raw_form_sends_what_was_asked(void) {
    printf("\nthe raw form emits exactly the count and the size it was given\n");
    radio_reset(true);
    char line[160];

    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 119u, 5u, 100u, 1000u) == NULL, "a 5-frame raw burst of 119 bytes arms");
    CHECK(radio.count == 0u, "and NOTHING has gone out yet -- arming is not sending");
    (void)iotdata_node_diagnostics_burst_str(line, sizeof(line));
    CHECK(strstr(line, "armed 5") != NULL, "the state reports the denominator");
    CHECK(strstr(line, "RUNNING") != NULL, "and that it is running");

    run_ms(1000u, 1500u);
    CHECK(radio.count == 5u, "five frames went out and not a sixth");
    CHECK(!iotdata_node_diagnostics_burst_running(), "and the burst is done");
    for (unsigned i = 0; i < 5u; i++)
        CHECK(radio.len[i] == 119u, "each frame is the size that was asked for");
    (void)iotdata_node_diagnostics_burst_str(line, sizeof(line));
    CHECK(strstr(line, "sent 5") != NULL && strstr(line, "refused 0") != NULL, "and the tally says five sent, none refused");
}

static void test_the_gap_is_honoured(void) {
    printf("\nthe spacing is the module's clock and not the test's call count\n");
    radio_reset(true);

    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 32u, 4u, 500u, 10000u) == NULL, "a 4-frame burst at 500ms arms");
    /* THE FIRST ONE GOES ON THE NEXT TICK, which is deliberate: an operator typing the verb wants
       to see something happen, and the gap is the spacing BETWEEN frames rather than a delay before
       the first. */
    run_ms(10000u, 10000u);
    CHECK(radio.count == 1u, "the first frame goes on the first tick");
    run_ms(10001u, 10499u);
    CHECK(radio.count == 1u, "and the second does NOT go early, however many ticks arrive");
    run_ms(10500u, 10500u);
    CHECK(radio.count == 2u, "the second goes when the gap has passed");

    /* ONE FRAME PER TICK AT MOST, AND THE NEXT GAP MEASURED FROM NOW. A tick that arrives late must
       not catch up by emitting the backlog -- that would turn a 500ms pacing test into a
       back-to-back test, silently, which is the one thing a pacing measurement cannot survive.
       ASSERTED OVER A RANGE OF TICKS AND NOT ONE, which is the correction this test needed: a
       single late tick emits one frame whether the module rebases its clock on `now` or on the due
       time it missed, so the single-tick version passed a mutation that reinstated the backlog.
       Ten ticks a millisecond apart separate the two: rebasing on `now` emits ONE, carrying the
       backlog emits ten. */
    run_ms(99000u, 99010u);
    CHECK(radio.count == 3u, "a very late tick emits ONE frame and then waits the gap again, rather than flushing the backlog");
}

static void test_a_refusing_radio_is_counted_not_hidden(void) {
    printf("\na radio that refuses is COUNTED -- a silent refusal would poison every count downstream\n");
    radio_reset(false);
    char line[160];

    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 250u, 3u, 10u, 1000u) == NULL, "the burst arms -- the platform does not know the radio's ceiling");
    run_ms(1000u, 1100u);
    (void)iotdata_node_diagnostics_burst_str(line, sizeof(line));
    CHECK(strstr(line, "sent 0") != NULL, "nothing was sent");
    CHECK(strstr(line, "refused 3") != NULL, "and all three are counted REFUSED, which is what locates a radio's ceiling");
    CHECK(!iotdata_node_diagnostics_burst_running(), "and a burst the radio refuses still FINISHES rather than spinning");
}

static void test_the_frame_form_is_a_frame(void) {
    printf("\nthe frame form emits a real iotdata frame the far end decodes and counts\n");
    radio_reset(true);

    CHECK(iotdata_node_diagnostics_burst_arm(STATION_THEM, 64u, 3u, 10u, 2000u) == NULL, "a 3-frame probe burst arms");
    run_ms(2000u, 2100u);
    CHECK(radio.count == 3u, "three probes went out");

    for (unsigned i = 0; i < 3u && i < radio.count; i++) {
        uint8_t variant = 0;
        uint16_t station = 0, sequence = 0;
        CHECK(iotdata_peek(radio.frame[i], radio.len[i], &variant, &station, &sequence) == IOTDATA_OK, "the probe's header reads back");
        /* THESE TWO ARE FORCED, NOT CHOSEN: iotdata_node_on_frame() returns early with no counter
           moving for any frame that is not DOWN or not addressed to this node. Get either wrong and
           the far end counts nothing, which would read as total radio loss. */
        CHECK(sequence == (uint16_t)IOTDATA_SEQUENCE_DOWN, "a probe is a DOWN frame, or the receiver drops it before any counter moves");
        CHECK(station == STATION_THEM, "and it is addressed to the station it was aimed at");

        iotdata_decoder_t dec;
        CHECK(iotdata_decode(radio.frame[i], radio.len[i], &dec) == IOTDATA_OK, "and it DECODES -- which is the half of this that tests the codec");
        CHECK(dec.tlv_count == 1u, "carrying exactly one TLV");
        if (dec.tlv_count >= 1u) {
            /* DISCRIMINATOR is what makes this need no new protocol: it is opaque bytes, it is in
               every node's receive mask, and the action a receiver takes on one is `// ignored`. */
            CHECK(dec.tlv[0].type == IOTDATA_NODE_TLV_DISCRIMINATOR, "and that TLV is a DISCRIMINATOR, which every node accepts and none acts upon");
            CHECK(dec.tlv[0].length >= IOTDATA_NODE_DIAGNOSTICS_BURST_PROBE, "whose value is at least the probe header");
            const uint8_t *const v = dec.tlv[0].raw;
            CHECK(((uint16_t)v[0] << 8 | v[1]) == STATION_US, "the probe header names THIS node as the sender -- the wire cannot, in a DOWN frame");
            CHECK(((uint16_t)v[2] << 8 | v[3]) == (int)i, "and the frame's index within its burst, so a gap is distinguishable from a tear");
        }
    }
    CHECK(radio.len[0] == 64u, "and the frame is the TOTAL size asked for, overhead included");
}

static void test_broadcast_and_sizes(void) {
    printf("\nthe one-to-many form, and the sizes the radio suite actually sweeps\n");
    radio_reset(true);

    CHECK(iotdata_node_diagnostics_burst_arm((uint16_t)IOTDATA_STATION_BROADCAST, 48u, 1u, 0u, 3000u) == NULL, "a broadcast probe arms");
    run_ms(3000u, 3010u);
    uint8_t variant = 0;
    uint16_t station = 0, sequence = 0;
    CHECK(radio.count == 1u && iotdata_peek(radio.frame[0], radio.len[0], &variant, &station, &sequence) == IOTDATA_OK, "and goes out");
    CHECK(station == (uint16_t)IOTDATA_STATION_BROADCAST, "addressed to everybody, which makes 'do all the devices hear each other' ONE transmission");

    /* THE SWEEP ITSELF. These are the sizes doc/radio.md names, and the reason the frame form works
       BACKWARDS from the total rather than computing the overhead by hand: the ask is what a test
       writes down, so the ask is what has to come out. */
    static const uint16_t sizes[] = { 15u, 119u, 120u, 206u, 240u };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        radio_reset(true);
        CHECK(iotdata_node_diagnostics_burst_arm(STATION_THEM, sizes[i], 1u, 0u, 4000u) == NULL, "each swept size arms");
        run_ms(4000u, 4010u);
        if (radio.count == 1u) {
            char why[96];
            (void)snprintf(why, sizeof(why), "a %u-byte probe is %u bytes on the wire", (unsigned)sizes[i], (unsigned)radio.len[0]);
            CHECK(radio.len[0] == (size_t)sizes[i], why);
            iotdata_decoder_t dec;
            CHECK(iotdata_decode(radio.frame[0], radio.len[0], &dec) == IOTDATA_OK, "and it decodes at every one of those sizes");
        } else
            CHECK(false, "a swept size produced no frame at all");
    }
}

static void test_it_reports_the_wire_length_not_the_ask(void) {
    printf("\nbelow the smallest frame the geometry allows, it reports what WENT OUT and names the ask\n");
    radio_reset(true);
    char line[200];

    /* AN ASK NOTHING CAN SATISFY. A frame needs a header and one TLV before any of the asked-for
       bytes exist, so a 6-byte probe comes out larger -- and reporting `6b` would be reporting the
       INSTRUCTION rather than the ACT, while every count at the far end divides by this number. */
    CHECK(iotdata_node_diagnostics_burst_arm(STATION_THEM, 6u, 1u, 0u, 7000u) == NULL, "a 6-byte probe arms -- the ask is legal, it just cannot be met exactly");
    run_ms(7000u, 7010u);
    CHECK(radio.count == 1u, "and one frame goes out");
    if (radio.count == 1u) {
        CHECK(radio.len[0] > 6u, "which is LARGER than the ask, because a frame has a floor");
        (void)iotdata_node_diagnostics_burst_str(line, sizeof(line));
        char want[32];
        (void)snprintf(want, sizeof(want), "%ub (asked 6b)", (unsigned)radio.len[0]);
        CHECK(strstr(line, want) != NULL, "and the report states the length that went on the wire, with the ask named beside it");
    }

    /* AND WHERE THE ASK IS MET, THE PARENTHESIS STAYS AWAY -- which is the common case and must not
       be cluttered by a reassurance. */
    radio_reset(true);
    CHECK(iotdata_node_diagnostics_burst_arm(STATION_THEM, 206u, 1u, 0u, 8000u) == NULL, "a 206-byte probe arms");
    run_ms(8000u, 8010u);
    (void)iotdata_node_diagnostics_burst_str(line, sizeof(line));
    CHECK(strstr(line, "206b every") != NULL, "an ask that was met reports just the size");
    CHECK(strstr(line, "asked") == NULL, "and says nothing about having been asked, because there is nothing to say");
}

static void test_stop(void) {
    printf("\nstopping a burst partway through\n");
    radio_reset(true);
    char line[160];

    CHECK(iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, 32u, 50u, 10u, 5000u) == NULL, "a long burst arms");
    run_ms(5000u, 5025u);
    const unsigned part = radio.count;
    CHECK(part > 0u && part < 50u, "and is partway through");
    iotdata_node_diagnostics_burst_stop();
    run_ms(5026u, 6000u);
    CHECK(radio.count == part, "stop means stop -- not one more frame goes out");
    (void)iotdata_node_diagnostics_burst_str(line, sizeof(line));
    CHECK(strstr(line, "armed 50") != NULL && strstr(line, "done") != NULL, "and the state still reports the denominator it was given, which is what makes a stopped burst readable");
}

int main(void) {
    printf("test_node_diagnostics_burst: the sender half of the radio suite\n");
    test_idle_before_anything();
    test_it_refuses_what_it_cannot_do();
    test_the_raw_form_sends_what_was_asked();
    test_the_gap_is_honoured();
    test_a_refusing_radio_is_counted_not_hidden();
    test_the_frame_form_is_a_frame();
    test_broadcast_and_sizes();
    test_it_reports_the_wire_length_not_the_ask();
    test_stop();
    if (fails) {
        printf("\nFAILED (%d)\n", fails);
        return 1;
    }
    printf("\nall ok\n");
    return 0;
}
