/* TAKING A NODE OFF THE AIR ON PURPOSE (iotdata_node_offline.h), tested where its logic is.
 *
 * WHY A HOST SUITE. What this module decides is a time comparison and an expiry, and both have a
 * history in this project: a tick comparison written as `now > until` picks the wrong answer across
 * the 24.855-day wrap, and an expiry that nothing calls never fires. Neither fault would show on a
 * bench inside one afternoon -- the first needs a month of uptime and the second looks exactly like
 * "somebody muted it and forgot", which is the thing an operator would conclude and stop looking.
 *
 * AND THE COUNTER IS PART OF THE CONTRACT, not decoration. A silenced node and a node nobody asked
 * to speak are indistinguishable in a log, so `stat_muted` is the only evidence that a mute was in
 * force during the window being read -- which is the whole purpose of the module. A test that let
 * it double-count would hand a reader a discrepancy against a peer's receive count that was never
 * on the air.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata.h"
#include "iotdata_variant.h"
#include "iotdata_node.h"
#include "iotdata_node_offline.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* ---- 1. THE ORDINARY LIFE OF A MUTE: asked for, in force, lapsed ------------------------- */
static void test_a_mute_lapses_on_its_own(void) {
    printf("\n1. a mute with a duration lapses without anybody ticking it\n");
    iotdata_node_offline_clear();
    _iotdata_node_offline = (iotdata_node_offline_t){ 0 }; /* the counter too: this is test one */

    CHECK(!iotdata_node_offline(1000u), "a fresh node is on the air");
    iotdata_node_offline_set(60u, 1000u);
    CHECK(iotdata_node_offline(1000u), "and is off it the instant it is asked to be");
    CHECK(iotdata_node_offline(60000u), "still off it a second before the deadline");

    /* THE BOUNDARY IS NOT INCLUSIVE, stated because the alternative is a mute that outlives its
       stated duration by one tick and a reader who cannot tell 60s from 61s. */
    CHECK(!iotdata_node_offline(61000u), "and back on the air at EXACTLY its deadline");
    CHECK(!iotdata_node_offline(61001u), "and stays on it -- the lapse is not a momentary blip");

    /* NOTHING CALLED AN EXPIRY TICK, which is the design: the state lapses the first time anybody
       asks after the deadline. A separate tick would be a fourth thing to wire into three
       applications and the first one to be forgotten. */
}

/* ---- 2. THE WRAP, which is the fault a bench could not find in a month -------------------- */
static void test_the_wrap(void) {
    printf("\n2. a mute that straddles the tick wrap\n");
    iotdata_node_offline_clear();

    /* SET 10s BEFORE THE WRAP, so the deadline is 5s PAST it and `until_ms` is numerically TINY
       while `now_ms` is enormous. Written as `now > until` this reads as "already expired" and the
       mute would never take effect at all. */
    const uint32_t before = 0xFFFFFFFFu - 10000u;
    iotdata_node_offline_set(15u, before);
    CHECK(iotdata_node_offline(before), "it is in force when asked at the moment it was set");
    CHECK(iotdata_node_offline(before + 5000u), "and five seconds later, still before the wrap");
    CHECK(iotdata_node_offline(before + 14000u), "AND ACROSS THE WRAP, where a plain `now > until` comparison reads it as long expired");
    CHECK(!iotdata_node_offline(before + 15000u), "and lapses at its deadline, measured as a difference");
}

/* ---- 3. INDEFINITE, which only a cable may ask for --------------------------------------- */
static void test_forever_and_who_may_ask(void) {
    printf("\n3. an indefinite mute, and the door that refuses one\n");
    iotdata_node_offline_clear();

    iotdata_node_offline_set(IOTDATA_NODE_OFFLINE_FOREVER, 1000u);
    CHECK(iotdata_node_offline(1000u), "the console door may ask for an indefinite mute");
    CHECK(iotdata_node_offline(1000u + (86400u * 1000u)), "and a day later it is still in force -- nothing lapses it but a clear or a reset");
    iotdata_node_offline_clear();
    CHECK(!iotdata_node_offline(1000u), "and a clear ends it");

    /* THE OVER-AIR DOOR REFUSES IT, and this is the assertion that matters most in the file. A
       sensor that stops transmitting stops advertising its receive window; a gateway holds down
       frames until it hears one advertised; so the command that would undo an indefinite mute
       could never be delivered. The timer is the only way back, so the timer is mandatory. */
    CHECK(!iotdata_node_offline_set_checked(IOTDATA_NODE_OFFLINE_FOREVER, 1000u), "the OVER-AIR door refuses an indefinite mute");
    CHECK(!iotdata_node_offline(1000u), "and refusing means refusing: the node did not go quiet");
    CHECK(iotdata_node_offline_set_checked(30u, 1000u), "while a bounded one over the air is accepted");
    CHECK(iotdata_node_offline(1000u), "and takes effect");
    iotdata_node_offline_clear();
}

/* ---- 4. THE COUNTER, which is the only evidence a mute was ever in force ------------------ */
static void test_the_counter_counts_frames_not_questions(void) {
    printf("\n4. the withheld count\n");
    iotdata_node_offline_clear();
    _iotdata_node_offline = (iotdata_node_offline_t){ 0 };

    CHECK(!iotdata_node_offline_withholds(1000u), "an online node withholds nothing");
    CHECK(iotdata_node_offline_muted() == 0u, "and counts nothing");

    iotdata_node_offline_set(60u, 1000u);
    CHECK(iotdata_node_offline_withholds(2000u), "a muted node withholds a frame");
    CHECK(iotdata_node_offline_withholds(3000u), "and the next one");
    CHECK(iotdata_node_offline_muted() == 2u, "two frames, counted once each");

    /* ASKING IS NOT WITHHOLDING, which is why the predicate and the transmit hook are separate
       functions. A transmit path that tested the state twice would otherwise double every figure,
       and a reader comparing this against a peer's receive count would chase a gap that was never
       on the air. */
    CHECK(iotdata_node_offline(4000u), "asking the state");
    CHECK(iotdata_node_offline(4000u), "and asking again");
    CHECK(iotdata_node_offline_muted() == 2u, "does not move the count: it counts FRAMES, not questions");

    /* AND IT OUTLIVES THE STATE, because "was this node muted during the run" is asked after the
       fact -- by which time the mute has lapsed and taken its own explanation with it. */
    iotdata_node_offline_clear();
    CHECK(!iotdata_node_offline(5000u), "the mute is cleared");
    CHECK(iotdata_node_offline_muted() == 2u, "and the count SURVIVES it, so a log read later still says a mute was in force");

    /* A LAPSE RATHER THAN A CLEAR KEEPS IT TOO, which is the path that actually happens in the
       field: nobody clears these, they run out. */
    iotdata_node_offline_set(10u, 6000u);
    CHECK(iotdata_node_offline_withholds(7000u), "a third frame is withheld under a new mute");
    CHECK(!iotdata_node_offline(20000u), "the mute lapses on its own");
    CHECK(iotdata_node_offline_muted() == 3u, "and the count still stands at three");
}

/* ---- 5. WHAT AN OPERATOR READS ----------------------------------------------------------- */
static void test_the_line_an_operator_reads(void) {
    printf("\n5. the reported line\n");
    char buf[96];
    iotdata_node_offline_clear();
    _iotdata_node_offline = (iotdata_node_offline_t){ 0 };

    CHECK(strstr(iotdata_node_offline_str(buf, sizeof(buf), 1000u), "online") != NULL, "an online node says so");
    iotdata_node_offline_set(60u, 1000u);
    (void)iotdata_node_offline_withholds(2000u);
    const char *const s = iotdata_node_offline_str(buf, sizeof(buf), 31000u);
    CHECK(strstr(s, "OFFLINE") != NULL, "a muted node says OFFLINE");
    CHECK(strstr(s, "30s left") != NULL, "and how long is left, which is the figure somebody is waiting on");
    CHECK(strstr(s, "1 frame(s) withheld") != NULL, "and what it has cost so far");

    iotdata_node_offline_set(IOTDATA_NODE_OFFLINE_FOREVER, 1000u);
    CHECK(strstr(iotdata_node_offline_str(buf, sizeof(buf), 61000u), "indefinitely") != NULL, "an indefinite mute is named as such rather than reporting a nonsense deadline");

    /* READING THE LINE IS ITSELF A QUERY, so it must lapse an expired mute like any other ask --
       otherwise `diag offline` would report OFFLINE on a node that is already transmitting again. */
    iotdata_node_offline_clear();
    iotdata_node_offline_set(5u, 1000u);
    CHECK(strstr(iotdata_node_offline_str(buf, sizeof(buf), 99000u), "online") != NULL, "and asking for the line after the deadline reports -- and leaves -- an ONLINE node");
    CHECK(!iotdata_node_offline(99000u), "which it really is");

    /* A BUFFER TOO SMALL TO SAY ANYTHING IS NOT A CRASH, which is the one thing every _str in this
       tree has to agree about. */
    CHECK(iotdata_node_offline_str(NULL, 0u, 1000u) != NULL, "a null buffer returns something printable");
}

int main(void) {
    printf("test_node_offline: taking a node off the air on purpose\n");
    test_a_mute_lapses_on_its_own();
    test_the_wrap();
    test_forever_and_who_may_ask();
    test_the_counter_counts_frames_not_questions();
    test_the_line_an_operator_reads();
    if (fails) {
        printf("\nFAILED (%d)\n", fails);
        return 1;
    }
    printf("\nall ok\n");
    return 0;
}
