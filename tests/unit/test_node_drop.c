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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 0u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) < 0,
          "a count of zero is refused");
    CHECK(iotdata_node_drop_add(0u, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) < 0, "and so is a rule aimed in no direction");
    CHECK(!iotdata_node_drop_armed(), "neither left anything behind");
}

/* `first n` -- THE OPENING EXCHANGE, which is what a recovery test usually wants: lose the start and
   watch the re-ask put it right. */
static void test_the_first_n_matches_go_and_then_it_stops(void) {
    printf("\nfirst n: the opening n matches are lost and everything after arrives\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 2u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed at slot 0");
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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, ID_A, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_NTH, 2u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed on the second");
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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 3u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed on every third");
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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, ID_A, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed");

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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed wide, outbound");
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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, 5, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed on chunk 5");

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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, IOTDATA_CONTENT_RANGES, 0u, 9, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed on an ask covering chunk 9");
    len = ranges_of(ID_A, 8u, 4u);
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "a range of 8..11 asks for it, so the ask never leaves");
    len = ranges_of(ID_A, 0u, 4u);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "a range of 0..3 does not");

    /* A MANIFEST NAMES NO CHUNKS, so a chunk-aimed rule never takes one. Correct rather than a gap:
       a rule like that is asking about the byte conversation, and a manifest is not part of it. */
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, 0, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "armed on chunk 0, any kind");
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
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_NTH, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0, "rule 0: the first chunks value");
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_NTH, 2u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 1, "rule 1: the second");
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
        CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == (int)i, "a slot each");
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) < 0,
          "and the one past the end is REFUSED");
    iotdata_node_drop_clear();
    CHECK(!iotdata_node_drop_armed(), "clear empties the table");
}

/* WHAT IT REFUSES TO LOOK AT. A hook may hand this anything that arrived, so a value that is not a
   content value at all must be survivable -- and must not be dropped, because a rule that fires on
   something it could not parse is a rule that drops traffic nobody aimed it at. */
static void test_what_is_not_a_content_value_is_left_alone(void) {
    printf("\nwhat is not a content value is never dropped, however wide the rule\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0,
          "the widest rule there is");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, NULL, 0u), "nothing at all");
    uint8_t one = 0x00u;
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, &one, 0u), "a zero length");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, &one, 1u), "a single byte, too short to carry a content header");
    CHECK(_iotdata_node_drop_rules[0].seen == 0u, "and the rule saw none of them, so its counts stay about traffic it understood");
}

/* --- THE WORDS -----------------------------------------------------------------------------------
 *
 * WHY THE PARSE IS TESTED HERE AND IN DEPTH. It moved out of the recorder's console file on
 * 2026-12-12, when the gateway needed the same verb through MQTT -- and the thing a second door
 * threatens is not the module's arithmetic, which the sections above pin, but the GRAMMAR: that
 * `nth 2` means the same rule whichever door it was typed at. One function is what makes that true,
 * so this is the suite that holds the one function to its word.
 *
 * AND IT IS ASSERTED THROUGH BEHAVIOUR, not only through the line the command prints. A parse that
 * reports "rx chunks nth 2" and arms `first 2` would pass any amount of string matching; so each
 * case below also DRIVES the rule it just armed and checks which value is thrown away. That is the
 * only assertion that cannot be satisfied by a convincing message. */

static char g_said[16][192];
static int g_lines = 0;
static void say(const char *const line) {
    if (g_lines < 16)
        (void)snprintf(g_said[g_lines++], sizeof(g_said[0]), "%s", line);
}
static bool said(const char *const want) {
    for (int i = 0; i < g_lines; i++)
        if (strstr(g_said[i], want) != NULL)
            return true;
    return false;
}

/* `diag drop <words>` AS A CONSOLE WOULD HAND THEM OVER: the words AFTER the verb, which is the
   module's contract and what keeps it ignorant of who called it. strtok writes into its argument,
   so the copy is this function's and not the caller's string literal. */
static void command(const char *const words) {
    static char line[160]; /* NOT `buf`: that is the suite's fixture buffer, and -Wshadow is on */
    char *argv[12];
    int argc = 0;
    g_lines = 0;
    (void)snprintf(line, sizeof(line), "%s", words);
    for (char *w = strtok(line, " "); w != NULL && argc < 12; w = strtok(NULL, " "))
        argv[argc++] = w;
    iotdata_node_drop_command(argc, argv, say);
}

static void test_the_words_arm_the_rule_they_describe(void) {
    printf("\nthe words arm the rule they describe, and the rule then behaves that way\n");
    iotdata_node_drop_clear();
    command("rx chunks nth 2");
    CHECK(said("ARMED"), "it says it is armed, which is the line a suite asserts on before trusting a run");
    CHECK(said("rx"), "and the direction it took");
    CHECK(said("chunks nth 2"), "and the rule it understood, in the words that were typed");
    /* AND NOW DRIVE IT: `nth 2` must spare the first and take the second. ONE fixture, offered
       twice, because the selector counts MATCHES and not distinct values -- and because chunks_of()
       rewrites the shared buffer, so two lengths from two calls cannot both describe what is in
       it (which the first draft of this section did, and would have asserted against the wrong
       bytes while still passing). */
    const size_t n = chunks_of(ID_A, 0u, 1u);
    CHECK(n > 0u, "a chunks fixture");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, n), "the first answer is spared");
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, n), "and the second is taken -- which `first 2` would not do, so the selector really landed");
}

static void test_a_direction_a_kind_an_id_a_chunk_and_a_count_all_survive_the_parse(void) {
    printf("\nevery field a rule has can be reached from the words\n");
    iotdata_node_drop_clear();
    /* THE FULL SENTENCE, with the optional words in an order nobody would guess -- which is the
       point of their being order-free: a chunk aim after a selector must parse as well as before. */
    command("txrx ranges 001011 every 3 chunk 7");
    CHECK(said("ARMED"), "armed");
    CHECK(said("rxtx"), "both directions, which `txrx` and `rxtx` both say");
    CHECK(said("001011"), "the id, in the hex a console prints");
    CHECK(said("chunk 7"), "the chunk it is aimed at");
    CHECK(said("ranges every 3"), "the kind and the selector with its count");
    CHECK(_iotdata_node_drop_rules[0].id == ID_B, "and the id was read as HEX and not as decimal -- the one field where the base is not obvious");
    CHECK(_iotdata_node_drop_rules[0].chunk == 7, "the chunk as DECIMAL, which is how a chunk index is written everywhere else");
    CHECK(_iotdata_node_drop_rules[0].dir == (IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX), "and both direction bits are set");
}

static void test_words_that_cannot_be_obeyed_arm_nothing(void) {
    printf("\nwords that cannot be obeyed arm nothing, and say which word was the problem\n");
    /* THE FAILURE THIS GUARDS IS SILENT ARMING: a command the operator believes took effect, on a
       node that is dropping nothing, makes every recovery assertion downstream pass for the wrong
       reason. So each refusal is checked for BOTH halves -- it complains, and the table is empty. */
    iotdata_node_drop_clear();
    command("sideways chunks nth 1");
    CHECK(said("first word is rx, tx or txrx"), "a direction that is not one");
    CHECK(!iotdata_node_drop_armed(), "and nothing was armed");

    iotdata_node_drop_clear();
    command("rx");
    CHECK(said("say which"), "a direction and no kind: the kind is required and `any` has to be typed");
    CHECK(!iotdata_node_drop_armed(), "and nothing was armed -- a half-finished command must not arm the widest rule there is");

    iotdata_node_drop_clear();
    command("rx sausages nth 1");
    CHECK(said("say which"), "a kind that is not one");
    CHECK(!iotdata_node_drop_armed(), "and nothing was armed");

    iotdata_node_drop_clear();
    command("rx chunks nth 0");
    CHECK(said("count is 1..65535"), "a count of zero, which no selector can read");
    CHECK(!iotdata_node_drop_armed(), "and nothing was armed, rather than a rule that waits for ever");
}

/* THE BUG THE BENCH FOUND ON THIS ITEM'S FIRST RUN (2026-12-12), kept here because it is the most
 * instructive failure this module has had.
 *
 * `IOTDATA_NODE_CONSOLE_ARGC_MAX` was EIGHT and the longest legal rule is NINE words, so the
 * console dropped the final `3` of `... every 3`. The orphaned `every` then fell through to the id
 * branch -- and `strtoul("every", NULL, 16)` is 0xE, because every character of the word is a hex
 * digit. So the node armed a rule aimed at object 0x00000E with the default selector, printed
 * ARMED, and looked entirely healthy. Three things had to be true at once for that, and only one of
 * them was the console's fault.
 *
 * SO THE PARSE IS NOW STRICT IN BOTH DIRECTIONS: a word that takes a number and has none is a
 * refusal, and a bare word is an id only if it is WHOLLY a hex number in range. That is the general
 * rule and not a patch for one word: without the `end` check every typo in this grammar is a
 * plausible content id, because strtoul stops at the first character it cannot use and reports
 * success for the part it got. `first`, `chunk` and `nth` would have become 0xF, 0xC and 0 -- a
 * rule that is wrong in a different way each time, and never loudly. */
static void test_a_word_that_cannot_be_read_is_never_guessed_at(void) {
    printf("\na word this grammar cannot read is refused, never turned into a plausible id\n");

    /* THE EXACT SHAPE THE BENCH SAW: a selector whose count was cut off the end of the line. */
    iotdata_node_drop_clear();
    command("txrx ranges ABCDEF chunk 7 every");
    CHECK(said("needs a number after it"), "a selector with its count cut off says so");
    CHECK(!iotdata_node_drop_armed(), "and arms NOTHING -- the old behaviour armed a rule aimed at 0x00000E and called it ARMED");

    /* AND EVERY OTHER WORD THAT TAKES ONE, because the fall-through was common to all of them. */
    iotdata_node_drop_clear();
    command("rx chunks chunk");
    CHECK(said("needs a number after it") && !iotdata_node_drop_armed(), "`chunk` with nothing after it");
    iotdata_node_drop_clear();
    command("rx chunks nth");
    CHECK(said("needs a number after it") && !iotdata_node_drop_armed(), "`nth` with nothing after it");
    iotdata_node_drop_clear();
    command("rx chunks first");
    CHECK(said("needs a number after it") && !iotdata_node_drop_armed(), "`first` with nothing after it");

    /* A BARE WORD THAT IS NOT WHOLLY HEX IS NOT AN ID. `sideways` begins with no hex digit at all,
       `beef9zz` begins with four and then stops -- which is the dangerous one, because strtoul
       succeeds on it. */
    iotdata_node_drop_clear();
    command("rx chunks sideways");
    CHECK(said("is not a word here, nor a content id") && !iotdata_node_drop_armed(), "a word that is no part of this grammar");
    iotdata_node_drop_clear();
    command("rx chunks beef9zz");
    CHECK(said("is not a word here, nor a content id"), "a word that STARTS as hex and then stops -- the case strtoul reports as a success");
    CHECK(!iotdata_node_drop_armed(), "and it arms nothing rather than object 0xBEEF9");

    /* AND AN ID TOO BIG TO BE ONE. §4 makes a content id 24 bits, so a 32-bit word is not a
       narrower id -- it is a different number, and truncating it silently would aim the rule
       somewhere nobody typed. */
    iotdata_node_drop_clear();
    command("rx chunks 1ABCDEF");
    CHECK(said("is not a word here, nor a content id") && !iotdata_node_drop_armed(), "a number past the 24 bits §4 gives an id");

    /* A COUNT THAT IS NOT A NUMBER, for the same reason in the other field. */
    iotdata_node_drop_clear();
    command("rx chunks nth two");
    CHECK(said("is not a count") && !iotdata_node_drop_armed(), "a count that is a word");
    iotdata_node_drop_clear();
    command("rx chunks chunk seven");
    CHECK(said("is not a number") && !iotdata_node_drop_armed(), "a chunk that is a word");

    /* AND THE WHOLE RULE STILL WORKS, which is the half a strictness change can quietly break:
       nine words, every optional field, in an order nobody would guess. */
    iotdata_node_drop_clear();
    command("txrx ranges ABCDEF chunk 7 every 3");
    CHECK(said("ARMED"), "and the complete rule the bench could not type still arms");
    CHECK(_iotdata_node_drop_rules[0].id == 0xABCDEFu, "with the id it was given");
    CHECK(_iotdata_node_drop_rules[0].sel == IOTDATA_NODE_DROP_SEL_EVERY && _iotdata_node_drop_rules[0].n == 3u, "and the selector it was given");
}

static void test_the_table_fills_and_refuses_out_loud(void) {
    printf("\nthe table fills and refuses out loud, naming the way out\n");
    iotdata_node_drop_clear();
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++) {
        command("rx chunks first 1");
        CHECK(said("ARMED"), "a rule the table had room for");
    }
    command("rx chunks first 1");
    CHECK(said("REFUSED"), "and the one past the end is refused");
    CHECK(said("diag drop clear"), "and the message names the way out, because an operator reading it is stuck otherwise");
}

static void test_no_words_is_the_question_a_suite_asks(void) {
    printf("\nno words is the QUESTION -- what is armed, and what has it actually dropped\n");
    iotdata_node_drop_clear();
    command("");
    CHECK(said("nothing armed"), "an empty table says so, and shows the usage rather than nothing at all");
    CHECK(said("rx|tx|txrx"), "the usage comes from the module's own help, so it cannot describe a grammar the module does not have");

    command("rx chunks every 1");
    const size_t n = chunks_of(ID_A, 0u, 1u);
    CHECK(n > 0u, "a chunks fixture");
    CHECK(iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, n), "one value goes");
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, n), "and the other direction is not this rule's business");
    command("");
    /* THE COUNTS ARE THE WHOLE POINT. A lossiness suite reads `dropped` to verify its own premise,
       so a listing that showed the rule but not what it had done would leave every such suite
       asserting on an input it could not see. */
    CHECK(said("seen 1, dropped 1"), "and the listing carries both counts, which is what every lossiness assertion reads");
}

static void test_clear_forgets_everything(void) {
    printf("\n`clear` forgets everything, which is what a teardown depends on\n");
    iotdata_node_drop_clear();
    command("rx chunks every 1");
    command("tx ranges every 1");
    CHECK(iotdata_node_drop_armed(), "two rules armed");
    command("clear");
    CHECK(said("cleared"), "it says so");
    CHECK(!iotdata_node_drop_armed(), "and the table really is empty -- a suite killed by an outer timeout leaves this behind, so it has to be one word and reliable (P.16)");
    const size_t n = chunks_of(ID_A, 0u, 1u);
    CHECK(n > 0u && !iotdata_node_drop_should(IOTDATA_NODE_DROP_RX, buf, n), "and nothing is being dropped afterwards");
}

/* ------------------------------------------------------------------------------------------- */

/* CORRUPTION IS THE OTHER FAULT (I.59), and what has to be proved about it is a NEGATIVE: that
   nothing goes wrong with the value except the bytes. The scenario being staged is an object that
   arrives whole, assembles perfectly, and fails at commit -- so an instrument that broke the
   structure would stage a parse failure instead, and a parse failure is a thing the fleet already
   reports loudly. The interesting half of this test is therefore everything that did NOT change. */
static void test_a_corrupt_rule_changes_the_bytes_and_nothing_else(void) {
    printf("\na corrupt rule changes the bytes and nothing else about the value\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT) == 0,
          "armed to corrupt every outbound chunks value");
    const size_t len = chunks_of(ID_A, 0u, 4u);
    CHECK(len > 0u, "the fixture built");
    uint8_t before[sizeof(buf)];
    memcpy(before, buf, len);
    size_t runs_before = 0u, chunks_before = 0u;
    iotdata_content_chunks_tally(before, len, &runs_before, &chunks_before);

    CHECK(iotdata_node_drop_corrupt(IOTDATA_NODE_DROP_TX, buf, len), "it says it changed something");

    size_t differ = 0u, where = 0u;
    for (size_t i = 0; i < len; i++)
        if (buf[i] != before[i]) {
            differ++;
            where = i;
        }
    CHECK(differ == 1u, "exactly one byte moved -- more than one would be a different experiment, and a vaguer one");
    CHECK(where == len - 1u, "and it is the LAST byte, which a run boundary makes a payload byte by construction");
    CHECK((uint8_t)(buf[where] ^ before[where]) == 0x01u, "by a single bit, which is the flip a crc64 is guaranteed to catch rather than likely to");

    uint8_t kind = 0u;
    uint32_t id = 0u;
    CHECK(iotdata_content_header_decode(buf, len, &kind, NULL, &id) && kind == IOTDATA_CONTENT_CHUNKS && id == ID_A, "it still decodes, as the same sub-kind, for the same object");
    CHECK(iotdata_content_chunks_valid(buf, len), "it still ends exactly on a run boundary");
    size_t runs_after = 0u, chunks_after = 0u;
    iotdata_content_chunks_tally(buf, len, &runs_after, &chunks_after);
    CHECK(runs_after == runs_before && chunks_after == chunks_before, "and names the same runs and the same chunks, so it will land on the requester's high-water mark and `skipped` will stay 0");
    CHECK(_iotdata_node_drop_rules[0].seen == 1u && _iotdata_node_drop_rules[0].dropped == 1u, "and the rule counted it exactly once");
}

/* THE TWO ACTIONS ARE WALKED SEPARATELY, and the counters are half of why that matters: a suite
   asserts `dropped` to prove its own premise, so a discard rule quietly counting corruptions (or
   the reverse) would make every one of those assertions ambiguous -- and ambiguous in the direction
   that reads as success, which is this project's standing complaint about green denominators. */
static void test_the_two_actions_are_walked_separately(void) {
    printf("\na corrupt rule does not discard, a discard rule does not corrupt, and neither counts the other's traffic\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT) == 0, "a corrupt rule");
    const size_t len = chunks_of(ID_A, 0u, 2u);
    CHECK(len > 0u, "the fixture built");
    uint8_t before[sizeof(buf)];
    memcpy(before, buf, len);
    CHECK(!iotdata_node_drop_should(IOTDATA_NODE_DROP_TX, buf, len), "`should` says no: a corrupt rule never makes a value vanish");
    CHECK(memcmp(buf, before, len) == 0, "and the asking cost the value nothing");
    CHECK(_iotdata_node_drop_rules[0].seen == 0u, "the corrupt rule is not even counted as having seen it: the discard walk skips it BEFORE the tally");

    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, IOTDATA_CONTENT_CHUNKS, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD) == 0,
          "and the other way about: a discard rule");
    CHECK(!iotdata_node_drop_corrupt(IOTDATA_NODE_DROP_TX, buf, len), "`corrupt` says no");
    CHECK(memcmp(buf, before, len) == 0, "and not a byte moved");
    CHECK(_iotdata_node_drop_rules[0].seen == 0u, "nor did the discard rule count it");
}

/* A VALUE WITH NO PAYLOAD IS LEFT ALONE, and the case is real rather than theoretical: a four-byte
   CHUNKS value is I.56's NAK, which a holder sends to say it has none of what was asked. Its only
   bytes are its header, so mangling it would change the id or the sub-kind -- a mis-routed or
   ignored frame, which is a parse fault wearing a checksum fault's name. That is the one thing this
   instrument must not be able to stage by accident. */
static void test_a_value_with_no_payload_is_not_corrupted(void) {
    printf("\na header-only value has nothing to corrupt, and is not counted as though it had\n");
    iotdata_node_drop_clear();
    CHECK(iotdata_node_drop_add(IOTDATA_NODE_DROP_TX, (uint8_t)IOTDATA_NODE_DROP_KIND_ANY, 0u, IOTDATA_NODE_DROP_CHUNK_ANY, (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY, 1u, (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT) == 0,
          "armed as wide as this verb goes");
    const size_t len = iotdata_content_chunks_begin(buf, sizeof(buf), 1u, ID_A);
    CHECK(len == (size_t)IOTDATA_CONTENT_CHUNKS_SIZE, "a NAK is the header and nothing else");
    uint8_t before[sizeof(buf)];
    memcpy(before, buf, len);
    CHECK(!iotdata_node_drop_corrupt(IOTDATA_NODE_DROP_TX, buf, len), "it refuses to mangle it");
    CHECK(memcmp(buf, before, len) == 0, "so the NAK still says exactly what it said");
    CHECK(_iotdata_node_drop_rules[0].seen == 0u, "and it is not counted, because `seen` must not mean two things depending on the action");
}

/* THE WORD AT THE DOOR, AND THE LINE IT READS BACK. A suite confirms what it armed by reading that
   line, so the action has to be in it -- and the counter beside it has to be called `corrupted`,
   because a reader checking the premise of a corruption test must not be told that something went
   missing when the entire claim is that nothing did. */
static void test_the_corrupt_word_arms_a_corrupt_rule(void) {
    printf("\n`corrupt` is a word at the door, and the rule reads back as one\n");
    iotdata_node_drop_clear();
    command("tx chunks corrupt every 1");
    CHECK(iotdata_node_drop_armed(), "armed");
    CHECK(_iotdata_node_drop_rules[0].act == (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT, "as a corrupt rule");
    CHECK(said("chunks corrupt every 1"), "and it reads back with the action in it, in the words that were typed");
    CHECK(said("corrupted 0"), "its counter named for what it will have done, not for what it will not");
    CHECK(said("FAIL ITS CHECKSUM"), "and the warning names a symptom that is nothing like a discard's");

    iotdata_node_drop_clear();
    command("tx chunks 001011 corrupt chunk 3 nth 2");
    CHECK(iotdata_node_drop_armed() && _iotdata_node_drop_rules[0].act == (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT, "`corrupt` sits anywhere among the optional words, like every other one of them");
    CHECK(said("001011") && said("chunk 3") && said("chunks corrupt nth 2"), "and takes nothing away from the rest of the rule");

    iotdata_node_drop_clear();
    command("tx chunks every 1");
    CHECK(_iotdata_node_drop_rules[0].act == (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD, "and the word's ABSENCE still means discard, which is the default that has to stay the default");
    CHECK(said("dropped 0") && !said("corrupt"), "reading back as a drop, with a drop's counter and no mention of the other fault");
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
    test_the_words_arm_the_rule_they_describe();
    test_a_direction_a_kind_an_id_a_chunk_and_a_count_all_survive_the_parse();
    test_words_that_cannot_be_obeyed_arm_nothing();
    test_a_word_that_cannot_be_read_is_never_guessed_at();
    test_the_table_fills_and_refuses_out_loud();
    test_no_words_is_the_question_a_suite_asks();
    test_clear_forgets_everything();
    test_a_corrupt_rule_changes_the_bytes_and_nothing_else();
    test_the_two_actions_are_walked_separately();
    test_a_value_with_no_payload_is_not_corrupted();
    test_the_corrupt_word_arms_a_corrupt_rule();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
