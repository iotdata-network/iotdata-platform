/* THE DELIBERATE-LOSS INSTRUMENT (iotdata_node_drop.h), tested where its logic actually is.
 *
 * WHY A HOST SUITE AND NOT JUST A BENCH ITEM. What this module decides is which of a stream of
 * content values to throw away, and the interesting part is the arithmetic: three selectors, a
 * chunk-coverage test over runs and ranges, a direction mask, and two counters that a suite will
 * later ASSERT ON. Proving that on the air would need a transfer per case and would answer slowly
 * and ambiguously; here the whole stream is a loop, so every case is exact.
 *
 * AND IT MATTERS MORE THAN AN ORDINARY MODULE THAT THIS IS RIGHT, because every lossiness test
 * built on it inherits its correctness. A selector that fires on the wrong frame does not fail --
 * it quietly tests a different scenario than the one written down, and the suite still passes.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* iotdata_variant.h BEFORE iotdata_node.h, which is the suite's convention and not a preference:
   the variant header is what instantiates the maps the library links against, and the include ORDER
   in this project IS the dependency graph. */
#include "iotdata.h"
#include "iotdata_variant.h"
#include "iotdata_node.h"
#include "iotdata_node_drop.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define ID_A 0x001010u
#define ID_B 0x001011u

static uint8_t buf[240];

/* A CHUNKS VALUE CARRYING ONE RUN of `count` chunks from `start`, which is the shape the responder
   actually emits -- built with the library's own encoder so that a change to the wire format breaks
   this suite rather than letting it test a layout nothing uses. */
static size_t chunks_of(const uint32_t id, const uint16_t start, const uint8_t count) {
    static uint8_t payload[32 * 8];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)i;
    const size_t at = iotdata_content_chunks_begin(buf, sizeof(buf), 1u, id);
    const size_t put = iotdata_content_chunks_run_put(buf, sizeof(buf), at, start, count, payload, (size_t)count * 32u);
    /* `run_put` RETURNS THE RUN'S OWN SIZE AND NOT THE TOTAL, so the value's length is the header
       plus it. The first draft of this fixture returned `put` alone, which is four bytes short --
       and the symptom was that EVERY positive case failed while every negative case passed, because
       the walk fell off the end of a short value and matched nothing at all.
     *
     * WHICH IS EXACTLY THE FAILURE THIS MODULE EXISTS TO MAKE VISIBLE, suffered by its own suite: a
     * matcher that never matches is indistinguishable from traffic that was never targeted, unless
     * something checks. So the fixture is VALIDATED here (P.11: prove the instrument against a
     * known input) rather than trusted, and a broken one fails loudly in every case instead of
     * passing quietly in half of them. */
    const size_t len = (put > 0u) ? at + put : 0u;
    if (len == 0u || !iotdata_content_chunks_valid(buf, len)) {
        printf("  FAIL: the chunks fixture is not a valid value (start %u, count %u)\n", (unsigned)start, (unsigned)count);
        fails++;
        return 0u;
    }
    return len;
}

static size_t ranges_of(const uint32_t id, const uint16_t start, const uint8_t count) {
    const iotdata_content_range_t r = { .start = start, .count = count };
    return iotdata_content_ranges_encode(buf, sizeof(buf), 1u, id, 1u, &r, 1u);
}

static size_t manifest_of(const uint32_t id) {
    const iotdata_content_manifest_t m = { .id = id, .size = 128u, .hash = 0x1234u, .sig_id = 0u, .expiry_m = 0xFFFFu, .encoding = 0u, .generation = 1u, .name = "thing" };
    return iotdata_content_manifest_encode(buf, sizeof(buf), &m);
}

/* ------------------------------------------------------------------------------------------- */

/* THE DEFAULT STATE IS THE ONE THAT MATTERS MOST: off, and free. A table of zeroed rules must not
   read as "a rule that matches everything" -- which is why no field means "any" by being zero
   except the id, whose zero is unassignable by §4 anyway. */
static void test_nothing_is_dropped_until_something_is_armed(void) {
    printf("\nan unarmed node drops nothing, and asks nothing of the decoder to find that out\n");
    iotdata_node_drop_clear();
    CHECK(!iotdata_node_drop_armed(), "nothing is armed");
    const size_t len = chunks_of(ID_A, 0u, 4u);
    CHECK(len > 0u, "the fixture built");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "and a perfectly ordinary CHUNKS value survives");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "in either direction");

    /* AND A RULE THAT CANNOT FIRE IS REFUSED RATHER THAN STORED, because a test would otherwise arm
       it and wait for a loss that was never going to come. */
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 0u) < 0, "a count of zero is refused");
    CHECK(iotdata_node_drop_add(0u, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 1u) < 0, "and so is a rule aimed in no direction");
    CHECK(!iotdata_node_drop_armed(), "neither left anything behind");
}

/* `first n` -- THE OPENING EXCHANGE, which is what a recovery test usually wants: lose the start and
   watch the re-ask put it right. */
static void test_the_first_n_matches_go_and_then_it_stops(void) {
    printf("\nfirst n: the opening n matches are lost and everything after arrives\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 2u) == 0, "armed at slot 0");
    CHECK(iotdata_node_drop_armed(), "and the node says so");
    unsigned dropped = 0;
    for (unsigned i = 0; i < 6u; i++) {
        const size_t len = chunks_of(ID_A, (uint16_t)(i * 4u), 4u);
        if (iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len))
            dropped++;
    }
    CHECK(dropped == 2u, "exactly two of six went");
    CHECK(_iotdata_node_drop_rules[0].dropped == 2u, "and the rule counted both");
    CHECK(_iotdata_node_drop_rules[0].seen == 6u, "while having SEEN all six -- which is what tells a reader the rule was aimed correctly and simply finished");
}

/* `nth n` -- THE ONE THAT MATTERS MOST FOR rung-ng-2, because losing the SECOND frame of four is
 * what exposes loss amplification: under sequential assembly frames 3 and 4 then arrive perfectly
 * and are discarded for not landing on the high-water mark. A bigger burst is therefore RISKIER and
 * not merely slower, which is a claim about the design and not about the radio. */
static void test_only_the_nth_match_goes(void) {
    printf("\nnth n: one specific frame of a burst is lost and no other\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, ID_A, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_NTH, 2u) == 0, "armed on the second");
    bool went[5] = { false, false, false, false, false };
    for (unsigned i = 0; i < 5u; i++) {
        const size_t len = chunks_of(ID_A, (uint16_t)(i * 4u), 4u);
        went[i] = iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len);
    }
    CHECK(!went[0] && went[1] && !went[2] && !went[3] && !went[4], "the second went and the other four did not");
    CHECK(_iotdata_node_drop_rules[0].dropped == 1u, "one drop");
    CHECK(_iotdata_node_drop_rules[0].seen == 5u, "out of five matches");
}

/* `every n` -- a steady-state lossy link, for the question "does this finish at all" rather than
   "is this one recovery correct". */
static void test_every_nth_match_goes_for_ever(void) {
    printf("\nevery n: a steady fraction is lost, indefinitely\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 3u) == 0, "armed on every third");
    unsigned dropped = 0;
    for (unsigned i = 0; i < 12u; i++) {
        const size_t len = chunks_of(ID_A, (uint16_t)(i * 4u), 4u);
        if (iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len))
            dropped++;
    }
    CHECK(dropped == 4u, "four of twelve, which is every third and not a third of them rounded somehow");
    CHECK(_iotdata_node_drop_rules[0].seen == 12u, "all twelve matched the shape");
}

/* THE AIM: KIND, ID AND DIRECTION, each of which exists so a rule can be pointed at one half of one
 * exchange while the rest of a busy bench carries on. */
static void test_a_rule_is_aimed_and_misses_everything_else(void) {
    printf("\na rule aimed at one kind, one id and one direction leaves the rest alone\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, ID_A, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u) == 0, "armed");

    size_t len = chunks_of(ID_A, 0u, 4u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "its own target goes");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "the same value outbound does not -- the mask is checked and not assumed");

    len = chunks_of(ID_B, 0u, 4u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "another object's chunks do not");
    len = ranges_of(ID_A, 0u, 4u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "nor the ask for the same object");
    len = manifest_of(ID_A);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "nor its manifest");
    CHECK(_iotdata_node_drop_rules[0].seen == 1u, "and the rule only ever SAW the one it was aimed at");

    /* `any` AND NO ID: the widest rule there is, which must still respect the direction. */
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u) == 0, "armed wide, outbound");
    len = manifest_of(ID_B);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "a manifest goes");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "but only outbound");
}

/* THE CHUNK AIM, WHICH IS WHAT MAKES A TEST SAY WHAT IT MEANS. "Test that a specific chunk did not
 * get received and that a certain kind of recovery followed" (Matt) cannot be written as "drop the
 * 2nd frame", because WHICH chunks ride in which frame depends on the window the holder had and on
 * how much room was left after the header. Aiming at the chunk is stable across both. */
static void test_a_single_chunk_can_be_aimed_at_through_whatever_frame_carries_it(void) {
    printf("\nchunk n: the loss follows the chunk, whichever run happens to carry it\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, 5, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u) == 0, "armed on chunk 5");

    size_t len = chunks_of(ID_A, 0u, 4u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "a run of 0..3 does not carry it");
    len = chunks_of(ID_A, 4u, 4u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "a run of 4..7 does, so that frame goes");
    len = chunks_of(ID_A, 5u, 1u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "and so does a run that is only that chunk -- which is the re-ask arriving");
    len = chunks_of(ID_A, 6u, 4u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "a run past it does not");

    /* THE BOUNDARY, both ends, because an off-by-one here would silently test the wrong chunk. */
    len = chunks_of(ID_A, 2u, 3u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "2..4 stops one short of it");
    len = chunks_of(ID_A, 5u, 3u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "5..7 starts exactly on it");

    /* AND THE SAME AIM WORKS ON AN ASK, which is how a test loses the REQUEST for one chunk rather
       than the answer -- a different failure mode, and one the re-ask pacing has never met. */
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, IOTDATA_CONTENT_RANGES, 0u, 9, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u) == 0, "armed on an ask covering chunk 9");
    len = ranges_of(ID_A, 8u, 4u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "a range of 8..11 asks for it, so the ask never leaves");
    len = ranges_of(ID_A, 0u, 4u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "a range of 0..3 does not");

    /* A MANIFEST NAMES NO CHUNKS, so a chunk-aimed rule never takes one. Correct rather than a gap:
       a rule like that is asking about the byte conversation, and a manifest is not part of it. */
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, 0, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u) == 0, "armed on chunk 0, any kind");
    len = manifest_of(ID_A);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "a manifest is not taken by a chunk-aimed rule");
    len = chunks_of(ID_A, 0u, 1u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "while the chunk itself still is");
}

/* SEVERAL RULES AT ONCE, and the two properties that make a sweep legible: the decision is the OR of
 * them, and EVERY armed rule is consulted even after one has already decided to drop. The second is
 * easy to get wrong by returning early, and the symptom would be a `seen` count that undercounts --
 * so a rule about to fire on the next frame would be reported as never having seen this one. */
static void test_several_rules_are_all_consulted(void) {
    printf("\nseveral rules: the decision is their OR, and all of them keep honest counts\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_NTH, 1u) == 0, "rule 0: the first chunks value");
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_NTH, 2u) == 1, "rule 1: the second");
    size_t len = chunks_of(ID_A, 0u, 4u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "the first goes, by rule 0");
    len = chunks_of(ID_A, 4u, 4u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "the second goes, by rule 1");
    len = chunks_of(ID_A, 8u, 4u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, len), "the third survives both");
    CHECK(_iotdata_node_drop_rules[0].seen == 3u && _iotdata_node_drop_rules[1].seen == 3u, "and BOTH rules saw all three, because the loop does not stop at the first to fire");
    CHECK(_iotdata_node_drop_rules[0].dropped == 1u && _iotdata_node_drop_rules[1].dropped == 1u, "with one drop each");

    /* THE TABLE IS FINITE AND SAYS SO, rather than silently discarding the rule a sweep just
       asked for -- which would be the worst failure this module could have, because the test would
       then prove a scenario nobody wrote. */
    iotdata_node_drop_clear();
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++)
        CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 1u) == (int)i, "a slot each");
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 1u) < 0, "and the one past the end is REFUSED");
    iotdata_node_drop_clear();
    CHECK(!iotdata_node_drop_armed(), "clear empties the table");
}

/* WHAT IT REFUSES TO LOOK AT. A hook may hand this anything that arrived, so a value that is not a
   content value at all must be survivable -- and must not be dropped, because a rule that fires on
   something it could not parse is a rule that drops traffic nobody aimed it at. */
static void test_what_is_not_a_content_value_is_left_alone(void) {
    printf("\nwhat is not a content value is never dropped, however wide the rule\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u) == 0, "the widest rule there is");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, NULL, 0u), "nothing at all");
    uint8_t one = 0x00u;
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, &one, 0u), "a zero length");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, &one, 1u), "a single byte, too short to carry a content header");
    CHECK(_iotdata_node_drop_rules[0].seen == 0u, "and the rule saw none of them, so its counts stay about traffic it understood");
}

int main(void) {
    printf("test_node_drop\n");
    test_nothing_is_dropped_until_something_is_armed();
    test_the_first_n_matches_go_and_then_it_stops();
    test_only_the_nth_match_goes();
    test_every_nth_match_goes_for_ever();
    test_a_rule_is_aimed_and_misses_everything_else();
    test_a_single_chunk_can_be_aimed_at_through_whatever_frame_carries_it();
    test_several_rules_are_all_consulted();
    test_what_is_not_a_content_value_is_left_alone();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
