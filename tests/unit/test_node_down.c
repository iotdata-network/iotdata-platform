// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_down.h -- the four functions nothing anywhere tested.
//
// WHY ONLY FOUR, AND HOW THAT WAS DECIDED. An audit by function over `iotdata-platform/tests/unit`
// said this module had 31 functions and 2 references, which looked like the least-tested thing in
// the node. **That audit had the wrong scope**: the relay's own suite (`relay/test/test_node.c`,
// 771 checks) exercises most of it properly -- the flood, offer/window round trips, topics, TTLs,
// told caps, station eviction, with a pool-leak check at the end. Re-running the audit across EVERY
// suite is what produced the real list, and it is short:
//
//     iotdata_node_down_acted                0 everywhere
//     iotdata_node_down_hash                 0 directly (exercised only through offer)
//     iotdata_node_down_topic_of             0 everywhere
//     iotdata_node_down_window_remaining_ms  0 everywhere
//
// The lesson is the audit's own: **a coverage audit is only as good as the set of suites it reads**,
// and a confident "31 functions untested" would have had somebody rewrite tests that already exist.
//
// WHAT THESE FOUR HAVE IN COMMON: they are the arithmetic the table's decisions rest on, and each
// has a failure mode that is silent. A zero hash would make every empty slot match. A topic
// mis-derived is a bound quietly lost. A window mis-measured sends into a node that is not
// listening, or holds back a frame that would have fitted -- which is exactly what finding 22 cost
// for months, and group 4 is the unit-level statement of it.
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <inttypes.h>

#include "d_platform_linux.h"
#include "d_common.h"
#include "d_format.h"
#include "d_module_filestore.h" /* iotdata_node_content.h names d_filestore_t */
#include "iotdata_variant.h"
#include "iotdata_node.h"
#include "iotdata_node_stations.h"
#include "iotdata_node_content.h"
#include "d_module_buffers.h" /* the frame pool a held slot references */
#include "iotdata_node_down.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define POOL_COUNT  8u
#define POOL_STRIDE 264u
BUFFER_POOL_DECLARE(t_pool, POOL_COUNT, POOL_STRIDE);

/* ---- 1. THE HASH IS THE IDENTITY, and it must never be 0 ------------------------------------
 *
 * A down frame has no identity of its own -- its sequence is invariant -- so the hash of the whole
 * frame IS the key, in the dup table, in the acted table, everywhere. Two properties carry all of
 * that, and only one of them is obvious.
 *
 * THE NON-OBVIOUS ONE: `return h == 0u ? 1u : h`, with the comment "never 0, so an empty slot never
 * matches". An empty acted/dup slot is zero-initialised, so a frame hashing to 0 would match every
 * unused slot and be treated as already seen -- a command silently refused, once in 4 billion
 * frames, un-debuggable. The guard is one `?:` and nothing tested it. */
static void test_hash(void) {
    printf("\n1. the frame's hash is its identity\n");
    const uint8_t a[] = { 0x05, 0x7D, 0x00, 0x00, 0x40, 0x0A, 0x02, 0x01, 0x00 };
    uint8_t b[sizeof(a)];
    memcpy(b, a, sizeof(a));

    CHECK(iotdata_node_down_hash(a, sizeof(a)) == iotdata_node_down_hash(b, sizeof(b)), "the same bytes hash the same, which is what makes a re-sent command a duplicate");
    b[sizeof(b) - 1] ^= 0x01u;
    CHECK(iotdata_node_down_hash(a, sizeof(a)) != iotdata_node_down_hash(b, sizeof(b)), "and ONE changed byte is a different down -- the whole content-addressed model rests on this");
    CHECK(iotdata_node_down_hash(a, 4u) != iotdata_node_down_hash(a, 5u), "length is part of the identity too: a prefix is not the same frame");

    /* THE ZERO GUARD, SEARCHED FOR rather than asserted on a hand-picked input, because no input
       hashing to 0 is known -- the point is that IF one exists the guard catches it. FNV-1a over a
       four-byte space is 4 billion inputs; a few hundred thousand is enough to show the guard is
       reachable code and that nothing in the sweep slips through as 0. */
    unsigned zeroes = 0;
    uint8_t probe[4];
    for (uint32_t i = 0; i < 400000u; i++) {
        probe[0] = (uint8_t)i;
        probe[1] = (uint8_t)(i >> 8);
        probe[2] = (uint8_t)(i >> 16);
        probe[3] = (uint8_t)(i >> 24);
        if (iotdata_node_down_hash(probe, sizeof(probe)) == 0u)
            zeroes++;
    }
    CHECK(zeroes == 0u, "no frame hashes to 0 across 400k inputs: a zero hash would match every EMPTY slot and refuse a real command as a duplicate");
    CHECK(iotdata_node_down_hash((const uint8_t *)"", 0u) != 0u, "and a zero-length frame still hashes non-zero, rather than aliasing an empty slot");
}

/* ---- 2. `acted`: have I already DONE this? -------------------------------------------------
 *
 * A DIFFERENT QUESTION FROM THE DUP TABLE, and the gateway calls it on every down it sends. The dup
 * table asks "have I SEEN this frame" to bound a flood; this asks "have I ACTED on it" so that a
 * frame arriving twice by two paths is not acted on twice. Nothing tested it anywhere. */
static void test_acted(void) {
    printf("\n2. acted: a frame arriving twice is acted on once\n");
    iotdata_node_down_acted_t acted;
    memset(&acted, 0, sizeof(acted));
    const uint8_t f1[] = { 0x0A, 0x02, 0x01, 0x00 };
    const uint8_t f2[] = { 0x0A, 0x02, 0x02, 0x00 };

    CHECK(!iotdata_node_down_acted(&acted, f1, sizeof(f1), 1000u), "the first sight of a frame is NOT a repeat -- so the caller acts");
    CHECK(iotdata_node_down_acted(&acted, f1, sizeof(f1), 1100u), "the second sight IS, so the caller does not act twice");
    CHECK(acted.stat_repeats == 1u, "and the repeat is counted, because a silent suppression nobody can see is indistinguishable from a lost frame");
    CHECK(!iotdata_node_down_acted(&acted, f2, sizeof(f2), 1200u), "a DIFFERENT frame is not a repeat of the first, however close together they arrive");

    /* THE WINDOW IS FINITE, and that is deliberate: this is a short memory against duplicate
       ARRIVALS, not the day-long dup table. Past it, the same bytes are a new instruction. */
    CHECK(!iotdata_node_down_acted(&acted, f1, sizeof(f1), 1000u + (uint32_t)IOTDATA_NODE_DOWN_ACTED_WINDOW_MS + 1u),
          "past the acted window the same bytes are a NEW instruction: this is a guard against double delivery, not a day-long veto");

    CHECK(!iotdata_node_down_acted(NULL, f1, sizeof(f1), 1u), "a NULL table answers 'not acted' rather than faulting -- the caller then acts, which is the safe direction");
    CHECK(!iotdata_node_down_acted(&acted, NULL, 4u, 1u), "and so does a NULL frame");
    CHECK(!iotdata_node_down_acted(&acted, f1, 0u, 1u), "and a zero-length one, which has no identity to remember");
}

/* ---- 2b. the DISCRIMINATOR: the one way out of everything group 2 just proved ---------------
 *
 * EVERY TABLE IN THIS HEADER KEYS ON THE HASH, which group 1 asserted and group 2 showed the
 * consequence of: identical bytes are one command. That is correct, and it leaves an operator
 * whose command did not arrive with nothing to do -- re-sending it is re-sending a frame every
 * node already threw. The DISCRIMINATOR is the protocol's answer and this is the first thing in
 * the tree to mint one (NOTES_ISSUES.md I.8).
 *
 * THE ONLY PROPERTY REQUIRED OF THE VALUE IS THAT IT NEVER REPEATS inside the longest window that
 * would reject a frame -- a week, the broadcast TTL. Not that it is a time, not that it is
 * ordered, not that it is unguessable. So that is what is asserted, and specifically at the two
 * places it would plausibly break: two calls in the SAME MILLISECOND (a script, not a person), and
 * the tick's 49.7-day wrap. */
static void test_discriminator(void) {
    printf("\n2b. a discriminator is what lets a repeat through\n");
    uint8_t d1[IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN], d2[IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN];

    CHECK(iotdata_node_down_discriminator(d1, sizeof(d1), 1000u) == (size_t)IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN, "a discriminator is four bytes wide");
    CHECK(iotdata_node_down_discriminator(d2, sizeof(d2), 2000u) == (size_t)IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN, "and minting a second one succeeds too");
    CHECK(memcmp(d1, d2, sizeof(d1)) != 0, "two discriminators differ -- which is the entire job");

    /* THE SAME MILLISECOND IS THE CASE THAT MATTERS, because it is the one a tick alone gets
       wrong, and getting it wrong reintroduces the exact bug the discriminator exists to fix: two
       frames with the same discriminator are one frame again. A person cannot click twice in a
       millisecond; the system test that drives this in a loop very nearly can. */
    CHECK(iotdata_node_down_discriminator(d1, sizeof(d1), 5000u) > 0u, "a discriminator at 5000ms");
    CHECK(iotdata_node_down_discriminator(d2, sizeof(d2), 5000u) > 0u, "and another at the SAME 5000ms");
    CHECK(memcmp(d1, d2, sizeof(d1)) != 0, "still differ: the tick is not fine enough on its own, so the value steps past itself");

    /* AND ACROSS THE WRAP. 49.7 days in, the tick goes backwards; a value that simply echoed it
       would repeat values it had already issued, and a frame sent a week earlier is still being
       held by somebody. Running AHEAD of the tick for a while is the price and it buys the only
       property that matters. */
    CHECK(iotdata_node_down_discriminator(d1, sizeof(d1), 0xFFFFFFFFu) > 0u, "a discriminator at the top of the tick");
    CHECK(iotdata_node_down_discriminator(d2, sizeof(d2), 0u) > 0u, "and one after it wrapped to 0");
    CHECK(memcmp(d1, d2, sizeof(d1)) != 0, "differ across the wrap too: never repeating is the requirement, tracking the clock is not");

    /* NEVER REPEATING, SAID AS A SWEEP rather than as three hand-picked pairs -- and with the tick
       STUCK, which is the adversarial input: every value must still be new. 4096 of them also
       walks the whole low byte 16 times, so a minter that forgot a byte would collide here. */
    uint32_t seen[4096];
    unsigned collisions = 0;
    for (unsigned i = 0; i < 4096u; i++) {
        uint8_t d[IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN];
        (void)iotdata_node_down_discriminator(d, sizeof(d), 7777u);
        seen[i] = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | (uint32_t)d[3];
        for (unsigned j = 0; j < i; j++)
            if (seen[j] == seen[i])
                collisions++;
    }
    CHECK(collisions == 0u, "4096 discriminators minted off ONE frozen tick are 4096 distinct values");

    /* IT MOVES THE HASH, which is the claim that connects this group to group 1: appending these
       bytes to a frame must change what iotdata_node_down_hash() makes of it, or the whole
       mechanism is decoration. */
    const uint8_t frame[] = { 0x05, 0x7D, 0x00, 0x00, 0x40, 0x0A, 0x02, 0x01, 0x00 };
    uint8_t with[sizeof(frame) + IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN];
    memcpy(with, frame, sizeof(frame));
    (void)iotdata_node_down_discriminator(with + sizeof(frame), IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN, 9000u);
    CHECK(iotdata_node_down_hash(frame, sizeof(frame)) != iotdata_node_down_hash(with, sizeof(with)), "a discriminated frame hashes differently from the frame it was made from");

    /* AND THE ACTED TABLE -- the thing that actually refuses a repeat -- lets it through. This is
       the unit-level statement of what the system test asserts on hardware. */
    iotdata_node_down_acted_t acted;
    memset(&acted, 0, sizeof(acted));
    CHECK(!iotdata_node_down_acted(&acted, frame, sizeof(frame), 1000u), "the command is acted on");
    CHECK(iotdata_node_down_acted(&acted, frame, sizeof(frame), 1100u), "sent again unchanged, it is a repeat and is NOT");
    CHECK(!iotdata_node_down_acted(&acted, with, sizeof(with), 1200u), "but sent again DISCRIMINATED, inside the same window, it is acted on -- the discriminator is what made the difference");

    /* NO ROOM IS NOT A FAILURE, and the distinction is the caller's: 0 means "send it
       undiscriminated", because a command that goes out as a repeat still beats one that does not
       go out at all. */
    CHECK(iotdata_node_down_discriminator(d1, (size_t)IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN - 1u, 1u) == 0u, "too little room mints nothing, rather than a short value that is not a discriminator");
    CHECK(iotdata_node_down_discriminator(NULL, sizeof(d1), 1u) == 0u, "and a NULL buffer mints nothing");
}

/* ---- 3. `topic_of`: what a frame is a RE-STATEMENT of ---------------------------------------
 *
 * ONLY A CONTENT MANIFEST HAS A TOPIC. Everything else -- a command, a report -- is not a
 * re-statement of anything, so it has none and the dedup keys on the frame hash alone. The gateway
 * derives this in ONE place on purpose; its own comment says a caller that forgot would "silently
 * lose the bound", and that is the shape of every failure here: a lost topic does not error, it
 * just stops counting re-statements against a station's allowance. */
static void test_topic_of(void) {
    printf("\n3. topic_of: only a manifest is a re-statement of something\n");
    const uint8_t anything[] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08 };

    CHECK(iotdata_node_down_topic_of((uint8_t)IOTDATA_NODE_TLV_CONTROL, anything, sizeof(anything)) == 0u, "a CONTROL frame has no topic: a command is not a re-statement of anything");
    CHECK(iotdata_node_down_topic_of((uint8_t)IOTDATA_NODE_TLV_STATUS, anything, sizeof(anything)) == 0u, "nor a STATUS one");
    CHECK(iotdata_node_down_topic_of((uint8_t)IOTDATA_NODE_TLV_CONTENT, NULL, 8u) == 0u, "a NULL value is refused rather than decoded");
    CHECK(iotdata_node_down_topic_of((uint8_t)IOTDATA_NODE_TLV_CONTENT, anything, 0u) == 0u, "and so is an empty one");
    /* NOT A MANIFEST, though it IS content: the kind byte decides, and a chunk or a request must
       not be counted against a manifest allowance. */
    CHECK(iotdata_node_down_topic_of((uint8_t)IOTDATA_NODE_TLV_CONTENT, anything, sizeof(anything)) == 0u, "and CONTENT that is not a MANIFEST has no topic either -- the kind byte decides, not the TLV type");
}

/* ---- 4. `window_remaining_ms`: THE ARITHMETIC FINDING 22 CORRUPTED ---------------------------
 *
 * HOW MUCH OF THE WINDOW IS LEFT -- the number that decides whether a held frame goes now, and the
 * one the dead-stack advert destroyed for months. The sensor listened for 30 seconds; the gateway,
 * reading an advert with no duration, applied IOTDATA_NODE_RECEIVE_WINDOW_S_DEFAULT -- **5** -- and
 * held back every frame needing more airtime than that.
 *
 * SO THIS GROUP ASSERTS THE RELATIONSHIP THAT WAS BROKEN: what a station's advert SAYS is what the
 * table BELIEVES. Read through the public accessor, with the window installed the way a real snoop
 * installs it.
 *
 * AND THE FUTURE-WINDOW CASE, which is subtler than it looks: `window_at_ms` is when the window
 * OPENS, so a stated delay puts it ahead of now, `now_ms - window_at_ms` UNDERFLOWS to an enormous
 * unsigned, the `<` test fails and the answer is 0 -- "nothing available yet", so the frame is
 * HELD. The whole delayed-window behaviour rides on an unsigned underflow being the right answer. */
static void test_window_remaining(void) {
    printf("\n4. window_remaining_ms: what the advert says is what the table believes\n");
    iotdata_node_down_t ds;
    BUFFER_POOL_INIT(t_pool, POOL_COUNT, POOL_STRIDE, 0);
    iotdata_node_down_init(&ds, &t_pool);
    iotdata_node_down_set_scan_ms(&ds, 0);

    const uint16_t station = 0x57Du;
    size_t out = 0;

    /* A STATION NOBODY HAS HEARD FROM has no window, and 0 means "do not send". */
    CHECK(iotdata_node_down_station_window_ms(&ds, station) == 0u, "a station never heard from has no window, so nothing is sent to it speculatively");

    /* AN ADVERT STATING 30 SECONDS -- what a bench sensor actually says, now that it can. */
    iotdata_node_receive_t rx;
    memset(&rx, 0, sizeof(rx));
    rx.has_duration = true;
    rx.duration_s = 30u;
    (void)iotdata_node_down_window(&ds, station, &rx, 0u, 10000u, &out);
    CHECK(iotdata_node_down_station_window_ms(&ds, station) == 30000u, "a stated 30s window is believed as 30000ms -- the advert is the ONLY source for this number");

    /* AND AN ADVERT STATING NOTHING falls back to the compiled default, which is the finding-22
       path: identical on the air to a healthy node, and six times too short on this bench. */
    const uint16_t other = 0x153u;
    iotdata_node_receive_t silent;
    memset(&silent, 0, sizeof(silent));
    (void)iotdata_node_down_window(&ds, other, &silent, 0u, 10000u, &out);
    const uint32_t assumed_ms = iotdata_node_down_station_window_ms(&ds, other);
    CHECK(assumed_ms == (uint32_t)IOTDATA_NODE_RECEIVE_WINDOW_S_DEFAULT * 1000u, "an advert stating NO duration is believed as the compiled default, not as the station's real window");
    CHECK(assumed_ms != 30000u, "which is NOT what a bench sensor's window is -- this is finding 22's cost, stated as arithmetic: a corrupted advert is indistinguishable from a node that chose to say nothing");
    printf("     a silent advert buys %ums of believed window where the node offers 30000ms\n", assumed_ms);

    /* A WINDOW IN THE FUTURE holds rather than sends, by unsigned underflow. */
    const uint16_t later = 0x0F1u;
    iotdata_node_receive_t delayed;
    memset(&delayed, 0, sizeof(delayed));
    delayed.has_duration = true;
    delayed.duration_s = 30u;
    delayed.has_delay = true;
    delayed.delay_s = 60u;
    (void)iotdata_node_down_window(&ds, later, &delayed, 0u, 10000u, &out);
    CHECK(iotdata_node_down_station_window_ms(&ds, later) == 30000u, "a delayed window is still a 30s window once it opens");
    CHECK(iotdata_node_down_window(&ds, later, &delayed, 0u, 10000u, &out) == BUFFER_NONE, "but nothing is handed out while it is still in the FUTURE: the frame is held for a node that is not listening yet");

    (void)iotdata_node_down_clear(&ds);
}

/* ---- 4b. A COMPUTED WINDOW IS NOT A WITNESSED ONE, so it may not discard the only copy -------
 *
 * I.7(b). Two statements reach `window_at_ms` and the table used to treat them alike:
 *
 *   "I am listening NOW"        delay 0, heard this instant      -- a witness
 *   "I will be listening in N"  a countdown we keep on its behalf -- arithmetic
 *
 * On the second, `offer_topic` transmitted once and HELD NOTHING. A sensor's real window rides its
 * transmit cadence rather than its stated interval (I.7(a)), so the believed opening and the real
 * one overlap about 1.7% of the time at the shipped defaults -- and the 99% case was a command lost
 * to a sum, with every counter in the system reading zero. The producer is real:
 * `iotdata_node_window_delay_s()` states that countdown on every RECEIVE report.
 *
 * THE ASSERTION IS ON THE HELD FRAME AND NOT ON THE VERDICT, because the verdict is the same either
 * way -- the frame is transmitted in both cases. What differs is whether a second chance survives,
 * which is a handle in a slot. (The relay suite drives the delivery round trip; this pins the one
 * decision.) */
static void test_window_provenance(void) {
    printf("\n4b. a computed window does not discard the only copy (I.7(b))\n");
    iotdata_node_down_t ds;
    BUFFER_POOL_INIT(t_pool, POOL_COUNT, POOL_STRIDE, 0);
    iotdata_node_down_init(&ds, &t_pool);
    iotdata_node_down_set_scan_ms(&ds, 0);

    const uint8_t cmd[] = { 0x01, 0x02, 0x03, 0x04 };
    const uint32_t bps = 2400u;
    size_t out = 0;

    iotdata_node_receive_t now_rx, later_rx;
    memset(&now_rx, 0, sizeof(now_rx));
    now_rx.has_duration = true;
    now_rx.duration_s = 30u;            /* and NO delay: it is listening as we hear it */
    memcpy(&later_rx, &now_rx, sizeof(later_rx));
    later_rx.has_delay = true;
    later_rx.delay_s = 60u;             /* a countdown, which is what a real report carries */

    /* ONE HELPER FOR BOTH CASES, so the only difference between them is the advert. Returns true
       when the table kept a copy of the frame. */
    struct {
        uint16_t station;
        const iotdata_node_receive_t *rx;
        uint32_t offer_at_ms;
    } cases[2] = {
        { 0x57Du, &now_rx, 11000u },    /* window opens at 10000, so 1s into a 30s window */
        { 0x0F1u, &later_rx, 71000u },  /* opens at 10000+60000, so 1s into ITS 30s window */
    };
    bool held[2] = { false, false };
    for (int i = 0; i < 2; i++) {
        (void)iotdata_node_down_window(&ds, cases[i].station, cases[i].rx, bps, 10000u, &out);
        iotdata_node_down_station_t *const st = iotdata_node_down_station_find(&ds, cases[i].station);
        CHECK(st != NULL, "the station is in the table after a snoop");
        CHECK(iotdata_node_down_window_remaining_ms(st, cases[i].offer_at_ms) > 0u, "and its window is open at the instant we offer -- otherwise this case proves nothing");
        const buffer_handle_t frame = buffer_acquire(&t_pool);
        CHECK(buffer_valid(&t_pool, frame), "a frame to offer");
        buffer_write(&t_pool, frame, cmd, sizeof(cmd));
        (void)iotdata_node_down_offer_topic(&ds, cases[i].station, cmd, sizeof(cmd), frame, bps, 0u, cases[i].offer_at_ms);
        buffer_unref(&t_pool, frame);
        for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++)
            if (buffer_valid(&t_pool, st->slot[j].frame))
                held[i] = true;
    }

    CHECK(!held[0], "a WITNESSED open window delivers now and keeps nothing -- a held copy would be a second delivery");
    CHECK(held[1], "a COMPUTED open window delivers now AND keeps a copy, so a wrong sum costs a duplicate instead of the command");

    (void)iotdata_node_down_clear(&ds);
}

/* ---- 5. THE VERDICT AND ITS NAME, which are two tables that must agree -----------------------
 *
 * `iotdata_node_down_ev_name()` had zero assertions anywhere (doc/node.md finding 29), and it is
 * half of a pair: `down_transmit()` decides what happens to the frame and `ev_name()` decides what
 * the log line says happened. STATUS's signed-key trap in its purest form -- two tables over one
 * enum with nothing making them agree -- and this is the sweep that makes them.
 *
 * THE INVARIANT IS ONE SENTENCE: DUP is the only verdict that does not transmit, and it is the only
 * one named "duplicate". Both halves default to the DUP case, so a value added to the enum without
 * a case here comes out as a duplicate that is silently not sent -- which is the direction that
 * loses an operator's command, and the one worth failing a suite over.
 *
 * The misreading this pins is finding 11's, and it cost an hour: `down -> F1B (10 bytes, duplicate,
 * control)` in the gateway's log was read as "not sent", when the gateway transmits regardless
 * (finding 25). A log label describes what one layer DID with a frame, not what became of it. */
static void test_ev_names(void) {
    printf("\n5. the verdict and the word for it\n");
    const iotdata_node_down_ev_t all[] = { IOTDATA_NODE_DOWN_DUP, IOTDATA_NODE_DOWN_STORED, IOTDATA_NODE_DOWN_TRACKED };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        const char *const nm = iotdata_node_down_ev_name(all[i]);
        CHECK(nm != NULL && *nm != '\0', "every verdict has a word for it");
        /* the pair agrees: exactly the non-DUP verdicts transmit, and exactly DUP is "duplicate" */
        CHECK(iotdata_node_down_transmit(all[i]) == (all[i] != IOTDATA_NODE_DOWN_DUP), "and only DUP does not go on the air -- that silence is what bounds the flood");
        CHECK((strcmp(nm, "duplicate") == 0) == (all[i] == IOTDATA_NODE_DOWN_DUP), "and only DUP is called a duplicate: the name and the verdict cannot disagree");
    }
    CHECK(strcmp(iotdata_node_down_ev_name(IOTDATA_NODE_DOWN_STORED), "stored") == 0, "STORED says stored -- held for a window we expect to see");
    CHECK(strcmp(iotdata_node_down_ev_name(IOTDATA_NODE_DOWN_TRACKED), "tracked") == 0, "TRACKED says tracked -- remembered, not held");
    /* AND A VALUE FROM OUTSIDE THE ENUM falls to DUP, which is the safe-looking direction and so
       the one a reader must be able to tell apart: it is named, not blank, so a log line never
       goes silent on a verdict nobody taught this table about. */
    CHECK(strcmp(iotdata_node_down_ev_name((iotdata_node_down_ev_t)99), "duplicate") == 0, "an unknown verdict reads as a duplicate -- loud and wrong beats silent");
}

int main(void) {
    setbuf(stdout, NULL);
    printf("iotdata_node_down: the arithmetic the table's decisions rest on\n");
    test_hash();
    test_acted();
    test_discriminator();
    test_topic_of();
    test_window_remaining();
    test_window_provenance();
    test_ev_names();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
