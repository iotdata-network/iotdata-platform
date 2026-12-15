// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_schedule.c - the OFFERED half of the node protocol: the scheduler in
// iotdata_node_runtime.h, and the settings rules it reads.
//
// AGAINST A TEST DOUBLE, AND THAT IS THE POINT. The transmit hook records frames and can be told to
// refuse; the clock is a variable this file owns. So every branch is reachable before a single real
// module is plumbed in, which is what lets the modules follow one at a time afterwards rather than
// all at once. It is the same device test_node_content_lifecycle.c uses with its four nodes on a
// fake air.
//
// WHAT IT PINS, which is the mechanism and not any subject's use of it:
//   - AT_STARTUP fires ONCE, after the backoff, and never again
//   - ON_PERIOD fires on its cadence and not between, and two rules of one subject keep two clocks
//   - ON_CHANGE and ON_EVENT fire on a notification and are floored by the rule's period
//   - COALESCING: three notifications inside the floor produce ONE emission
//   - the `specific` match: 0 is any, a mask tests, a non-match is silent
//   - a REFUSED frame leaves the rule owed -- the stamp and the pending bit are both untouched
//   - ONE emission per tick, so a burst takes the application's own cadence
//   - the stamps are VOLATILE: beginning again restarts the schedule and re-arms startup
//
// AND ONE INTEGRATION, deliberately the thinnest one there is: VERSION, where ON_CHANGE and ON_EVENT
// have no meaning, so only AT_STARTUP and ON_PERIOD apply. If that works end to end the legs of the
// change are proven, and every later subject adds one feature to a path that already runs.
//
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <inttypes.h>
#include "iotdata_config.h"
#include "iotdata_variant.h"
#include "iotdata.h"
#include "iotdata_node.h"
#include "device/d_format.h"
#include "iotdata_node_version.h"
/* the STATUS groups this build has, before status.h seals the set (see the umbrella) */
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"
#include "iotdata_node_partial.h"
#include "iotdata_node_variant.h"
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_state.h"
#include "iotdata_node_settings.h"
#include "iotdata_node_firmware.h"
#include "iotdata_node_runtime.h"
#include "iotdata_node_schedule.h"

static int fails = 0;

#define STATION 0x0537 /* the one station every section runs as, so its startup offset is one value */
#define CHECK(c, m) \
    do { \
        if (c) \
            printf("  ok: %s\n", (m)); \
        else { \
            printf("  FAIL: %s\n", (m)); \
            fails++; \
        } \
    } while (0)

// ------------------------------------------------------------------------------------------------------------------------
// THE DOUBLE
// ------------------------------------------------------------------------------------------------------------------------

/* every frame it was asked to send, by the TLV type found inside it, plus a switch to refuse with */
static uint8_t g_sent[64];
static uint8_t g_sent_n;
static bool g_refuse;
static uint16_t g_tries; /* every attempt, refused or not: how OFTEN it asked is its own assertion */

/* AND THE KEYS OF THE LAST FRAME, which is what a SELECTION can only be checked by: a rule narrowed
   to one key still produces exactly one VERSION frame, so a count cannot tell the narrow report
   from the whole one. 32 bits covers key 0x00..0x1F, which is every key any subject selects by
   today; a key above that does not register, and the assertion that needed it would fail loudly
   rather than pass quietly. */
static uint32_t g_last_keys;
static uint8_t g_last_type;

static void sink_reset(void) {
    g_sent_n = 0;
    g_last_keys = 0;
    g_last_type = 0xFF;
    g_tries = 0;
    g_refuse = false;
}

static bool sink_tx(const uint8_t *const p, const size_t len) {
    g_tries++;
    if (g_refuse)
        return false;
    /* decode far enough to know WHAT was sent: the subject is the point of every assertion here.
     *
     * PARTIAL IS NOT A SUBJECT AND IS SKIPPED, which it did not need to be until 2026-12-03. This
     * loop records every TLV in the frame, and `g_sent_n` is then read by assertions that mean
     * FRAMES ("the second tick sends the next") -- a proxy that held only while no report was ever
     * chunked. VARIANT's default answer became its whole suite that day, which is three frames,
     * and each one carries [PARTIAL][VARIANT]: so one emission started counting as two and two
     * assertions failed naming a cadence that had not changed. The marker describes the TLV that
     * FOLLOWS it rather than reporting anything itself, so it does not belong in a list of what
     * was reported -- and leaving it out also keeps it out of g_last_keys, where kvr_next over an
     * id/total/index triple would have invented keys. Frames are counted by g_tries, above. */
    iotdata_decoder_t d;
    if (iotdata_decode(p, len, &d) == IOTDATA_OK)
        for (uint8_t i = 0; i < d.tlv_count && g_sent_n < sizeof(g_sent); i++) {
            if (d.tlv[i].type == IOTDATA_TLV_TYPE_PARTIAL)
                continue;
            g_sent[g_sent_n++] = d.tlv[i].type;
            g_last_type = d.tlv[i].type;
            g_last_keys = 0;
            size_t cur = 0;
            uint8_t key, vlen;
            const uint8_t *val;
            while (iotdata_kvr_next(d.tlv[i].raw, d.tlv[i].length, &cur, &key, &val, &vlen))
                if (key < 32u)
                    g_last_keys |= (uint32_t)1u << key;
        }
    return true;
}

/* which keys the last frame carried, as the assertion reads best: both directions matter, because
   "the serial arrived" and "nothing else did" are two different failures. */
static bool last_has(const uint8_t type, const uint8_t key) {
    return g_last_type == type && (g_last_keys & ((uint32_t)1u << key)) != 0u;
}
static bool last_only(const uint8_t type, const uint32_t keys) {
    return g_last_type == type && g_last_keys == keys;
}
#define KEYBIT(k) ((uint32_t)1u << (k))

static uint8_t sink_count(const uint8_t type) {
    uint8_t n = 0;
    for (uint8_t i = 0; i < g_sent_n; i++)
        if (g_sent[i] == type)
            n++;
    return n;
}

static void st_cb(const uint16_t s, iotdata_node_status_t *const o) {
    (void)s;
    o->uptime_s = 1;
}

static iotdata_node_version_caps_t g_caps;
static iotdata_node_settings_t g_set;
static iotdata_node_t g_node;
static iotdata_node_params_t g_cfg;

/* A NODE WITH NOTHING SCHEDULED, so each section states its own rules and nothing leaks between
   them. `receive_always` keeps the window out of it: this file is about the schedule. */
static void node_fresh(void) {
    iotdata_node_settings_defaults(&g_set, STATION);
    for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT; t++)
        if (iotdata_node_tlv_is_reportable(t))
            (void)iotdata_node_settings_rules_set(&g_set, t, NULL, 0);
    g_cfg = (iotdata_node_params_t){ .caps = &g_caps, .status = st_cb, .tx = sink_tx, .settings = &g_set, .receive_always = true };
    iotdata_node_init(&g_node, STATION, NULL, 0u);
    iotdata_node_attach(&g_node, &g_cfg);
    sink_reset();
}

/* Append one rule. RETURNS FALSE WHEN THE SUBJECT IS FULL rather than overrunning the array, which
   the first version of this did -- and at RULES_MAX=1 it segfaulted on the second rule, in the
   harness rather than in the code under test. The bound belongs here as much as in rules_set(). */
static bool rule(const uint8_t subject, const uint8_t trigger, const uint16_t period_m, const uint16_t scope, const uint16_t specific) {
    iotdata_node_settings_rule_t rs[IOTDATA_NODE_SETTINGS_RULES_MAX];
    const uint8_t n = iotdata_node_settings_rule_count(&g_set, subject);
    if (n >= (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
        return false;
    for (uint8_t i = 0; i < n; i++)
        rs[i] = *iotdata_node_settings_rule_at(&g_set, subject, i);
    rs[n] = (iotdata_node_settings_rule_t){ .trigger = trigger, .period_m = period_m, .scope = scope, .specific = specific };
    return iotdata_node_settings_rules_set(&g_set, subject, rs, (uint8_t)(n + 1u));
}

/* run the schedule forward, one tick per step, and say how many frames went */
static uint8_t run(uint32_t *const now_ms, const uint32_t span_ms, const uint32_t step_ms) {
    uint8_t sent = 0;
    for (uint32_t t = 0; t < span_ms; t += step_ms) {
        *now_ms += step_ms;
        if (iotdata_node_schedule_tick(&g_node, *now_ms))
            sent++;
    }
    return sent;
}

#define BACKOFF ((uint32_t)IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP_BACKOFF_MS)

/* AN ENTROPY WORD THAT PUTS THIS STATION'S OFFSET WHERE A SECTION WANTS IT -- found rather than
   computed, so this file does not carry a second copy of the derivation and cannot agree with a
   stale one. Every section below begins with OFFSET_MS so its numbers can be read as written. */
static uint32_t entropy_for_offset(const uint16_t station, const uint32_t want_ms) {
    for (uint32_t e = 0; e < 1000000u; e++)
        if (iotdata_node_schedule_offset_ms(station, e) == want_ms)
            return e;
    return 0; /* unreachable while the derivation is onto the window */
}

#define OFFSET_MS 10000u
static uint32_t g_entropy;
#define BEGIN(now) iotdata_node_schedule_begin(&g_node, (now), g_entropy)

// ------------------------------------------------------------------------------------------------------------------------

int main(void) {
    uint32_t now = 1000;
    g_entropy = entropy_for_offset(STATION, OFFSET_MS);

    printf("AT_STARTUP: once, at this node's own place in the startup window, and never again\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        BEGIN(now);
        CHECK(!iotdata_node_schedule_tick(&g_node, now), "nothing goes out in the pass that armed it");
        CHECK(iotdata_node_schedule_jitter_ms(&g_node) == OFFSET_MS, "this node's place in the startup window is where the entropy put it");
        CHECK(run(&now, OFFSET_MS - 2000u, 1000u) == 0, "and nothing before that moment arrives");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 0, "the offset is a real wait, not a formality");
        CHECK(run(&now, 4000u, 1000u) == 1, "exactly one frame once it does");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 1, "and it was VERSION");
        CHECK(run(&now, 10u * 60u * 1000u, 5000u) == 0, "and never again: at-startup is once");
    }

    printf("\nand the window is a WINDOW: a fleet that booted together does not announce in one second\n");
    {
        /* THE WHOLE POINT OF THE CONSTANT, in its own words: "a fleet that lost power together comes
           back together, and without this every node in it would announce itself in the same
           second". A fixed settle delay does not fix that -- it moves the collision thirty seconds
           later. So this asserts the SPREAD, and it asserts it over CONSECUTIVE station ids, which
           is the case a derivation that merely used the station would get wrong by one millisecond
           per node. */
        uint32_t seen[32];
        const uint8_t n = (uint8_t)(sizeof(seen) / sizeof(seen[0]));
        bool inside = true;
        for (uint8_t i = 0; i < n; i++) {
            seen[i] = iotdata_node_schedule_offset_ms((uint16_t)(0x100 + i), 0u);
            inside = inside && seen[i] < BACKOFF;
        }
        CHECK(inside, "every offset lands inside the window");
        uint8_t collisions = 0;
        uint32_t lo = UINT32_MAX, hi = 0;
        for (uint8_t i = 0; i < n; i++) {
            for (uint8_t k = (uint8_t)(i + 1u); k < n; k++)
                if (seen[i] == seen[k])
                    collisions++;
            if (seen[i] < lo)
                lo = seen[i];
            if (seen[i] > hi)
                hi = seen[i];
        }
        CHECK(collisions == 0, "thirty-two consecutive stations get thirty-two different offsets");
        /* NOT a pairwise minimum-distance test, which a handful of them will always fail by chance:
           32 draws from a 30-second window put about three pairs within a tenth of a second of each
           other, and that is the window working rather than the derivation failing. What must hold
           is that they REACH ACROSS it rather than bunching in one corner. */
        CHECK((hi - lo) > (BACKOFF - BACKOFF / 4u), "and they reach across the window rather than bunching in a corner of it");
        CHECK(iotdata_node_schedule_offset_ms(STATION, 1u) != iotdata_node_schedule_offset_ms(STATION, 2u), "and one station's own entropy still moves it, boot to boot");
    }

    printf("\nON_PERIOD: on the cadence, and not between\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_ON_PERIOD, 10, 0, 0); /* ten minutes */
        BEGIN(now);
        /* THE FIRST PERIOD CARRIES THE PHASE -- a period from begin() PLUS this node's offset, so a
           fleet that booted together does not re-collide on every period for ever after. */
        CHECK(run(&now, 10u * 60u * 1000u, 1000u) == 0, "nothing at ten minutes exactly: the first one is a phase late");
        CHECK(run(&now, OFFSET_MS + 2000u, 1000u) == 1, "and one when the phase has run too");
        /* now stands at about eleven minutes, so the next mark is nine minutes away and the window
           that must stay quiet is EIGHT -- the clock is absolute and the spans here are not */
        CHECK(run(&now, 8u * 60u * 1000u, 10000u) == 0, "nothing for the next eight");
        CHECK(run(&now, 2u * 60u * 1000u, 10000u) == 1, "and one at twenty");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 2, "two frames in twenty-two minutes, which is the cadence");
    }

#if IOTDATA_NODE_SETTINGS_RULES_MAX >= 2
    printf("\ntwo rules of one subject keep two clocks\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_PERIOD, 5, 0x01, 0);
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_PERIOD, 15, 0x3F, 0);
        BEGIN(now);
        (void)run(&now, 16u * 60u * 1000u, 10000u);
        /* 5, 10, 15 from the fast rule and 15 from the slow one -- four, and the fifteen-minute
           mark takes two ticks because only one frame goes per tick */
        CHECK(sink_count(IOTDATA_NODE_TLV_STATUS) == 4, "the fast rule fired three times and the slow one once");
    }
#endif

    printf("\nONE EMISSION PER TICK: a burst takes the application's own cadence\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        rule(IOTDATA_NODE_TLV_VARIANT, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u; /* past this node's moment in the startup window */
        CHECK(iotdata_node_schedule_tick(&g_node, now) && g_sent_n == 1, "the first tick sends one");
        CHECK(iotdata_node_schedule_tick(&g_node, now) && g_sent_n == 2, "the second sends the next, at the same instant");
        CHECK(iotdata_node_schedule_tick(&g_node, now) && g_sent_n == 3, "and the third the last");
        CHECK(!iotdata_node_schedule_tick(&g_node, now), "then nothing: three rules, three frames");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 1 && sink_count(IOTDATA_NODE_TLV_VARIANT) == 1 && sink_count(IOTDATA_NODE_TLV_STATUS) == 1, "one each, not three of one");
    }

    printf("\nA REFUSED FRAME CONSUMES NOTHING\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u; /* past this node's moment in the startup window */
        g_refuse = true;
        CHECK(!iotdata_node_schedule_tick(&g_node, now), "the transmit refused, so the tick reports nothing sent");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 0, "and nothing was recorded");
        g_refuse = false;
        CHECK(iotdata_node_schedule_tick(&g_node, now) && sink_count(IOTDATA_NODE_TLV_VERSION) == 1, "it was still OWED, and goes as soon as the radio takes it");
        CHECK(!iotdata_node_schedule_tick(&g_node, now), "and then it is done -- a refusal did not cost it, and a success did not repeat it");
    }

    printf("\nAND A STARTUP RULE IS NOT SPENT BY A BUSY RADIO -- the budget is in ATTEMPTS, and attempts are FREE\n");
    {
        /* THE QUESTION test_12's FIRST FULL-RUN FAILURE ASKS (2026-12-15). A relay booted into a
           full 42-suite run built ONE startup report where two rules were owed: reports=1,
           reports_failed=0, and the gateway heard VARIANT and never VERSION. reports_failed only
           moves for a frame that was BUILT and then refused, so the missing one was never built --
           and the only path that declines before building is a refusal from the emitter, which
           charges sched_tries and, at IOTDATA_NODE_SCHEDULE_TRIES, SPENDS THE STAMP.
           For a periodic rule spending the stamp means "next period", which is the right answer and
           is what the block below asserts. For an AT_STARTUP rule there is no next period: spending
           it is ABANDONMENT, and the report abandoned is the only one a manager ever gets from a
           node it has never met.
           AND THE BUDGET IS COUNTED IN ATTEMPTS, WHICH COST NOTHING. Every tick of the application's
           loop is one attempt, and the relay's loop (app_exec) has no delay in it at all, while a
           171-byte frame needs ~570ms of air at 2.4kbps. So eight attempts are eight MILLISECONDS
           of a radio that is simply busy with the frame the rule before it just queued -- which is
           why this is reproducible in a long run and not on an idle bench.
           EVERY TICK HERE IS AT THE SAME INSTANT, deliberately: that is what a tight loop is, and it
           is the thing the give-up test below cannot see, because it steps a second at a time. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u; /* past this node's moment in the startup window */
        g_refuse = true;
        for (int i = 0; i < IOTDATA_NODE_SCHEDULE_TRIES; i++)
            (void)iotdata_node_schedule_tick(&g_node, now);
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 0, "nothing went while the radio was busy, which is correct and is not the claim");
        g_refuse = false;
        (void)iotdata_node_schedule_tick(&g_node, now);
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 1, "and the identity STILL GOES once the radio frees: a startup rule has no next period to fall back on");
    }

    printf("\nAND A PERIODIC RULE IS NOT RETRIED FOR EVER EITHER: the give-up is per rule\n");
    {
        /* THE CASE EVERY NODE ALREADY HAS. The default settings give RECEIVE a period and nothing
           anywhere builds a RECEIVE report -- a window is advertised inside an outbound frame, not
           reported -- so without a bound the scheduler asks an absent builder on every pass of the
           application's loop, for ever. Here the refusal is the radio's, which is the same thing
           seen from here, and the point is that it STOPS.
           STILL TRUE AFTER X1, and deliberately: RECEIVE is the one type the dispatch has no entry
           for, because its rule IS the window specification rather than a request to report (see
           iotdata_node_settings.h, and the note above iotdata_node_build()). Giving it a builder
           makes the scheduler emit every node's window spec on a six-hour period, which is H1's
           decision to take and not a side effect to inherit. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_ON_PERIOD, 10, 0, 0);
        BEGIN(now);
        g_refuse = true;
        (void)run(&now, 11u * 60u * 1000u, 1000u); /* the mark is at ten, so this is past it and not past the next */
        CHECK(g_tries == (uint16_t)IOTDATA_NODE_SCHEDULE_TRIES, "it asked its budget of times and then stopped, rather than once per tick for a minute");
        /* and the stamp was spent, so the rule comes back on its NEXT period rather than at once */
        g_refuse = false;
        const uint16_t asked = g_tries;
        CHECK(run(&now, 60u * 1000u, 1000u) == 0, "a minute later it is not asking");
        CHECK(g_tries == asked, "and really is not asking");
        CHECK(run(&now, 10u * 60u * 1000u, 1000u) == 1, "and then its next period comes round and it goes");
    }

    printf("\nand two subjects on one cadence each keep it, neither spending the other's budget\n");
    {
        /* THIS SECTION USED TO PROVE that CONTENT's refusals did not spend VERSION's retry budget,
           CONTENT being a subject the scheduler would reach and no layer could build. X1 removed
           the premise rather than the property: the dispatch is complete over the reportable set,
           so a scheduled subject always reaches a builder and an EMPTY answer is the worst it can
           give. The per-rule budget stays covered by the section above, where the refusal is the
           transmit path's; what is worth asserting here now is that both rules are served. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_CONTENT, IOTDATA_NODE_TRIGGER_ON_PERIOD, 10, 0, 0);
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_ON_PERIOD, 10, 0, 0);
        BEGIN(now);
        /* an hour at a ten-minute cadence -- and a minute over, because the first mark of each
           carries this node's phase and the sixth would otherwise fall just outside the span */
        const unsigned went = run(&now, 61u * 60u * 1000u, 1000u);
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 6, "six VERSION in the hour");
        CHECK(sink_count(IOTDATA_NODE_TLV_CONTENT) == 6, "and six CONTENT, answered emptily -- H2 fills the body, not the schedule");
        CHECK(went == 12, "every due report went, neither subject starving the other");
    }

    printf("\nand a startup report is not retried for ever EITHER -- but giving up takes TIME, not passes\n");
    {
        /* THE PROPERTY HELD AND ITS MEASURE WAS WRONG (2026-12-15). This block ticked TRIES+2 times
           at ONE INSTANT and asserted the give-up, which turned the defect the section above
           describes into a guarantee: it was asserting that eight passes of a tight loop are enough
           to conclude a node's identity will never be heard. They are not, and a relay in a full run
           proved it. What is worth asserting has not changed -- a refusal that never stops being a
           refusal has to be given up on, or an unbuildable subject asks its builder for ever -- so
           the clock now MOVES between the attempts, which is what the budget was always meant to
           measure. The two blocks together are the whole claim: eight tries at one instant abandon
           nothing, and eight tries a second apart abandon the rule. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u; /* past this node's moment in the startup window */
        g_refuse = true;
        for (int i = 0; i < IOTDATA_NODE_SCHEDULE_TRIES + 2; i++) {
            (void)iotdata_node_schedule_tick(&g_node, now);
            now += (uint32_t)IOTDATA_NODE_SCHEDULE_TRY_INTERVAL_MS; /* a try costs one frame's worth of air */
        }
        g_refuse = false;
        CHECK(!iotdata_node_schedule_tick(&g_node, now), "after enough refusals it gives up rather than spending a battery on an identity the air is not carrying");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 0, "and it never went");
    }

    printf("\nON_CHANGE: a module tells, and the rule's period is a FLOOR\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_CONFIG, IOTDATA_NODE_TRIGGER_ON_CHANGE, 5, 0, 0); /* no oftener than 5m */
        BEGIN(now);
        CHECK(run(&now, 60u * 60u * 1000u, 10000u) == 0, "an hour with nothing happening sends nothing: a change rule is not a cadence");
        iotdata_node_schedule_changed(&g_node, IOTDATA_NODE_TLV_CONFIG, 0, now);
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a notification makes it due at once -- the floor is between emissions, not before the first");
        CHECK(sink_count(IOTDATA_NODE_TLV_CONFIG) == 1, "one CONFIG went");

        printf("  and COALESCING, which is why the module keeps the dirty flags and this keeps the clock\n");
        iotdata_node_schedule_changed(&g_node, IOTDATA_NODE_TLV_CONFIG, 0, now);
        iotdata_node_schedule_changed(&g_node, IOTDATA_NODE_TLV_CONFIG, 0, now);
        iotdata_node_schedule_changed(&g_node, IOTDATA_NODE_TLV_CONFIG, 0, now);
        CHECK(run(&now, 4u * 60u * 1000u, 10000u) == 0, "three changes inside the floor send nothing yet");
        CHECK(run(&now, 2u * 60u * 1000u, 10000u) == 1, "and then ONE frame, not three");
        CHECK(sink_count(IOTDATA_NODE_TLV_CONFIG) == 2, "two emissions for four changes, which is the whole point of a floor");
        CHECK(run(&now, 60u * 60u * 1000u, 10000u) == 0, "and it goes quiet again: nothing is owed");
    }

    printf("\nON_EVENT and the `specific` match, which this layer never interprets\n");
    {
        /* STATUS, NOT CONTENT, and the first draft of this used CONTENT and failed -- which was the
           scheduler being right. CONTENT has no builder: iotdata_node_build() leaves its case out,
           so a rule for it schedules correctly, fires, and the report refuses. That is `node.md`'s
           H2 reaching out and touching the first test to go near it. A subject's rules cannot be
           exercised before its builder exists, which is also why VERSION is the integration below. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_EVENT, 0, 0, 0x0004); /* one kind only */
        BEGIN(now);
        iotdata_node_schedule_event(&g_node, IOTDATA_NODE_TLV_STATUS, 0x0001, now);
        CHECK(!iotdata_node_schedule_tick(&g_node, now), "an event of a kind no rule asked for is silent");
        iotdata_node_schedule_event(&g_node, IOTDATA_NODE_TLV_STATUS, 0x0004, now);
        CHECK(iotdata_node_schedule_tick(&g_node, now), "and one that overlaps the mask fires");
        iotdata_node_schedule_event(&g_node, IOTDATA_NODE_TLV_STATUS, 0x0006, now);
        CHECK(iotdata_node_schedule_tick(&g_node, now), "overlapping is enough: it is a mask test and not an equality");
        /* a rule that narrows nothing takes everything, which is what 0 means */
        node_fresh();
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_EVENT, 0, 0, 0);
        BEGIN(now);
        iotdata_node_schedule_event(&g_node, IOTDATA_NODE_TLV_STATUS, 0x8000, now);
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a rule with specific 0 matches any event");

        /* AND THE HOLE, WHICH WAS ASSERTED HERE so that closing it would show up as a test that
           changed rather than as nothing at all. It has: X1 gave CONTENT an entry, so a scheduled
           CONTENT rule now reaches a builder and a frame goes, and §15 has since given that answer
           a BODY -- but not on THIS path: the runtime's own build_content() is the end-device one,
           with no content module behind it, so what it answers here is still legitimately empty.
           Which is why this asserts only that the schedule arrives somewhere. The bodies are
           asserted where the module is, in test_node_content_manifest.c. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_CONTENT, IOTDATA_NODE_TRIGGER_ON_EVENT, 0, 0, 0);
        BEGIN(now);
        iotdata_node_schedule_event(&g_node, IOTDATA_NODE_TLV_CONTENT, 0x0001, now);
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a CONTENT rule schedules and now BUILDS: X1 closed the hole it used to fall into");
    }

    printf("\nwants(): a module can ask before it pays to classify\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_CONTENT, IOTDATA_NODE_TRIGGER_ON_CHANGE, 0, 0, 0);
        CHECK(iotdata_node_schedule_wants(&g_node, IOTDATA_NODE_TLV_CONTENT, IOTDATA_NODE_TRIGGER_ON_CHANGE), "yes for the trigger that has a rule");
        CHECK(!iotdata_node_schedule_wants(&g_node, IOTDATA_NODE_TLV_CONTENT, IOTDATA_NODE_TRIGGER_ON_EVENT), "no for one that does not");
        CHECK(!iotdata_node_schedule_wants(&g_node, IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_CHANGE), "and no for another subject -- which is the work it saves");
    }

    printf("\nA WRITE REASSIGNS THE SLOTS, so the new rules do not inherit the old rules' clocks\n");
    {
        /* THE BUG THIS EXISTS FOR, seen on a bench: the timing state is a parallel array indexed by
           a subject's POSITION in the report table, and a write replaces the rules at those
           positions. A STATUS period written DOWN from six hours to two fired immediately, because
           the slot still held a stamp from boot and "more than two minutes have passed" was true of
           a rule that did not exist when that stamp was taken. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_PERIOD, 360, 0, 0); /* six hours */
        BEGIN(now);
        (void)run(&now, 30u * 60u * 1000u, 10000u); /* half an hour: nothing is due */
        CHECK(sink_count(IOTDATA_NODE_TLV_STATUS) == 0, "nothing in the first half hour of a six-hour rule");

        /* the write, as a manager makes it: the subject's whole list, replacing what was there */
        const uint32_t moved = iotdata_node_settings_dirty_take(); /* clear whatever the setup left */
        (void)moved;
        CHECK(iotdata_node_settings_rules_set(&g_set, IOTDATA_NODE_TLV_STATUS, &(iotdata_node_settings_rule_t){ .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 2 }, 1), "written");
        const uint32_t mask = iotdata_node_settings_dirty_take();
        CHECK((mask & (1u << IOTDATA_NODE_TLV_STATUS)) != 0u, "and the settings module says WHICH subject moved, which is what the reset needs");
        CHECK((mask & (1u << IOTDATA_NODE_TLV_VERSION)) == 0u, "and only that one");
        iotdata_node_schedule_rules_changed(&g_node, mask, now);

        /* a fresh clock: two minutes from the WRITE, not "immediately, because it has been thirty" */
        CHECK(run(&now, 2u * 60u * 1000u, 10000u) == 0, "nothing in the two minutes after the write");
        CHECK(run(&now, OFFSET_MS + 20000u, 10000u) == 1, "and then one, on the new period plus this node's phase");
        CHECK(run(&now, 2u * 60u * 1000u, 10000u) == 1, "and it keeps the new cadence");
    }

    printf("\nand an IDEMPOTENT write is not a change at all\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_PERIOD, 10, 0, 0);
        (void)iotdata_node_settings_dirty_take();
        /* the same list again, which a console or a config reload does all the time */
        CHECK(iotdata_node_settings_rules_set(&g_set, IOTDATA_NODE_TLV_STATUS, &(iotdata_node_settings_rule_t){ .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 10 }, 1), "accepted");
        CHECK(iotdata_node_settings_dirty_take() == 0u, "and nothing was dirtied: writing what is already there must not flush a store, report itself over the air, or reset a clock");
    }

    printf("\nA SLEEPY NODE: the platform clock restarts and the schedule does not\n");
    {
        /* THE CASE THAT BREAKS EVERY OTHER DESIGN. This struct lives in RTC memory on a sensor and
           survives deep sleep; esp_timer, which hw_time_ms() reads, RESTARTS AT ZERO on every wake.
           Stamped against that clock, every span would underflow after the first sleep and the node
           would re-run its whole schedule on every wake, for ever, on a battery.
           So the schedule keeps its own clock: a tick adds what the platform clock advanced, and the
           sleep -- which the platform clock will never show -- is added by the application, exactly
           as iotdata_node_window_advance() is already told the same cycle. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_ON_PERIOD, 60, 0, 0); /* hourly */
        uint32_t boot = 1000;
        BEGIN(boot);
        /* five cycles of: two seconds awake, then twenty minutes asleep. The platform clock starts
           again from ~0 each time, which is what the second argument to each tick is. */
        for (int cycle = 0; cycle < 5; cycle++) {
            uint32_t awake = 0; /* each wake's platform clock starts again, which is the whole point */
            (void)run(&awake, 2000u, 500u);
            iotdata_node_schedule_elapsed(&g_node, 20u * 60u * 1000u);
        }
        /* 100 minutes of wall time have passed across five sleeps, so an hourly rule is owed once
           and ONCE -- not five times, and not once per tick of the five wakes. */
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 1, "an hourly rule fired exactly once in a hundred minutes of sleeping");
        {
            uint32_t awake = 0;
            CHECK(run(&awake, 2000u, 500u) == 0, "and the wake after it is quiet: the clock did not jump");
        }
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 1, "still one");
        /* and it does keep its cadence: another hour of sleeping is another report */
        iotdata_node_schedule_elapsed(&g_node, 60u * 60u * 1000u);
        {
            uint32_t awake = 0;
            CHECK(run(&awake, 2000u, 500u) == 1, "the next hour comes round");
        }
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 2, "two in a hundred and sixty minutes");
    }

    printf("\nthe stamps are VOLATILE: beginning again restarts the schedule\n");
    {
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u; /* past this node's moment in the startup window */
        CHECK(iotdata_node_schedule_tick(&g_node, now), "it fires");
        CHECK(!iotdata_node_schedule_tick(&g_node, now), "and is done");
        /* which is what a reboot looks like from in here: the rules persisted, the stamps did not */
        BEGIN(now);
        now += OFFSET_MS + 1000u; /* past this node's moment in the startup window */
        CHECK(iotdata_node_schedule_tick(&g_node, now), "and after a restart it fires again, because that is what AT_STARTUP is for");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 2, "once per boot");
    }

    printf("\na node with nothing scheduled costs one comparison and goes nowhere\n");
    {
        node_fresh();
        BEGIN(now);
        CHECK(g_node.sched_idle, "it says so, rather than waking to find out");
        CHECK(run(&now, 24u * 60u * 60u * 1000u, 60000u) == 0, "and a day of ticks sends nothing");
    }

    printf("\nTHE INTEGRATION: VERSION, the thinnest subject there is\n");
    {
        /* ON_CHANGE and ON_EVENT have no meaning for VERSION -- what a node IS does not change
           while it runs -- so this exercises exactly the two triggers that do, which is what makes
           it the right first thing to flash. */
        node_fresh();
        CHECK(rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0), "a startup rule");
        /* THE SECOND RULE IS WHERE N BITES, and at RULES_MAX=1 it is REFUSED rather than dropped --
           which is the whole reason this suite is built a second time with a tighter table. */
        const bool two = rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_ON_PERIOD, 30, 0, 0);
        CHECK(two == (IOTDATA_NODE_SETTINGS_RULES_MAX >= 2), "and a periodic one, if this build has room for it");
        BEGIN(now);
        now += OFFSET_MS + 1000u; /* past this node's moment in the startup window */
        CHECK(iotdata_node_schedule_tick(&g_node, now), "the identity goes out once the backoff has passed");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == 1, "one VERSION at startup");
        CHECK(run(&now, 29u * 60u * 1000u, 10000u) == 0, "and then nothing for twenty-nine minutes");
        CHECK(run(&now, 2u * 60u * 1000u, 10000u) == (two ? 1u : 0u), "the periodic rule fires at thirty, where there is one");
        CHECK(sink_count(IOTDATA_NODE_TLV_VERSION) == (two ? 2u : 1u), "one because it booted, and one because it was due");
        /* and the frames are real ones, which is what makes this an integration rather than a mock:
           each went through iotdata_node_build_version and came back off the decoder as VERSION */
        for (uint8_t i = 0; i < g_sent_n; i++)
            CHECK(g_sent[i] == IOTDATA_NODE_TLV_VERSION, "and every frame decoded as VERSION, built by the real builder");
    }

    printf("\nTHE UNITS OF A RULE: a period is MINUTES and the window is SECONDS (E3)\n");
    {
        /* E3's whole subject. The wire carries no unit code -- deliberately, see THE UNITS OF A RULE
           in iotdata_node.h -- so what has to be true instead is that every conversion is written
           in terms of the one constant, and that the two quantities in a rule stay apart. */
        CHECK((unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS == (unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S * 1000u, "the unit agrees with itself in both forms");

        node_fresh();
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_PERIOD, 90, 0, 0);
        BEGIN(now);
        /* NINETY OF THEM, exactly: a minute short is nothing and a minute long is one. Written
           through the constant, so a rule read as seconds could not pass this by rounding. */
        CHECK(run(&now, 89u * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS, 10000u) == 0, "nothing at eighty-nine periods' worth");
        CHECK(run(&now, 1u * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS + OFFSET_MS + 20000u, 10000u) == 1, "and one at ninety, plus this node's phase");

        /* RECEIVE'S SCOPE IS A MAGNITUDE AND NOT A SELECTOR, which is the other half of E3 and the
           half that was live code: the scheduler hands a builder a scope BYTE, and a 300-second
           window truncated to one is 44. The accessor is the only named route to the window, and
           the scheduler passes nothing at all for that subject rather than passing 44. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_RECEIVE, IOTDATA_NODE_TRIGGER_ON_PERIOD, 360, 300, IOTDATA_CONTENT_KIND_BIT(IOTDATA_CONTENT_KIND_FIRMWARE));
        const uint16_t window = iotdata_node_settings_window_s(&g_set);
        CHECK(window == 300u, "the window reads back as the seconds it was written as");
        /* AND THE THIRD FIELD IS WHAT THE WINDOW IS FOR (U2): `specific`, a mask over content
           KINDS, which is what a manager writes to ratchet firmware without touching anything
           cheaper. Three quantities in one rule, three units, each read through a name that says
           which it is -- which is the whole of E3 applied to the subject that has all three. */
        CHECK(iotdata_node_settings_kinds(&g_set) == IOTDATA_CONTENT_KIND_BIT(IOTDATA_CONTENT_KIND_FIRMWARE), "and `specific` reads back as the kind mask");
        /* THE FIXTURE IS THE DANGEROUS CASE, asserted so that it stays dangerous: a window a scope
           byte COULD hold would prove nothing about the guard. What the guard does cannot be
           observed from here, because RECEIVE has no builder to be handed a scope (H1) -- which is
           why it was worth closing before there was one. */
        CHECK(window != (uint16_t)(uint8_t)window, "and it is a window a scope byte would mangle, which is the case the guard exists for");
        CHECK(iotdata_node_settings_interval_s(&g_set) == 360u * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S, "while the period beside it converts through the unit");
    }

    printf("\nA RULE THAT NAMES KEYS: the mask in a rule becomes the selection in a report\n");
    {
        /* WHAT THIS IS FOR. A scheduled report used to be the WHOLE subject whatever the rule said:
           a VERSION rule's scope was accepted, stored, reported back in SETTINGS, and then dropped
           at build time. So "tell me your serial every six hours" was a sentence a manager could
           write, a node could agree to, and nothing would honour -- the worst of the three.
           A COUNT CANNOT SEE THIS, which is why the sink learned to keep the keys: the narrow
           report and the whole one are both exactly one frame. */
#define MASK(k) ((uint16_t)(1u << (k)))

        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, MASK(IOTDATA_NODE_VERSION_SERIAL), 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u;
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a startup rule narrowed to the serial fires");
        CHECK(last_only(IOTDATA_NODE_TLV_VERSION, KEYBIT(IOTDATA_NODE_VERSION_SERIAL)), "and the frame carries the serial and NOTHING else");

        /* TWO KEYS, which is what a mask buys over a single key byte: one rule, two fields. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, (uint16_t)(MASK(IOTDATA_NODE_VERSION_SERIAL) | MASK(IOTDATA_NODE_VERSION_HARDWARE)), 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u;
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a rule naming two keys fires");
        CHECK(last_only(IOTDATA_NODE_TLV_VERSION, KEYBIT(IOTDATA_NODE_VERSION_SERIAL) | KEYBIT(IOTDATA_NODE_VERSION_HARDWARE)), "and the frame carries exactly those two");

        /* BIT 0 IS A KEY LIKE ANY OTHER, which a scope byte read as a key number could not say: 0
           is "everything" there, so HARDWARE -- key 0x00 -- would have been the one field in the
           one subject that a rule could never ask for on its own. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, MASK(IOTDATA_NODE_VERSION_HARDWARE), 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u;
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a rule naming key ZERO fires");
        CHECK(last_only(IOTDATA_NODE_TLV_VERSION, KEYBIT(IOTDATA_NODE_VERSION_HARDWARE)), "and asks for key 0x00 alone, which `0 means all` makes unsayable");

        /* AND A MASK OF ZERO IS STILL EVERYTHING, so every rule written before this existed means
           what it always meant. The four detected keys always go; this node's caps table is empty
           and its host hashes no image, so those two are absent for their own reasons. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, 0, 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u;
        CHECK(iotdata_node_schedule_tick(&g_node, now), "an unscoped rule fires");
        CHECK(last_has(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_VERSION_HARDWARE) && last_has(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_VERSION_FIRMWARE) && last_has(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_VERSION_SOFTWARE) &&
                  last_has(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_VERSION_SERIAL),
              "and carries the whole identity, as it did before a rule could narrow one");

        /* A KEY THIS NODE HAS NOTHING FOR IS AN EMPTY ANSWER AND AN ANSWER, which is this tree's
           rule everywhere else (an empty VARIANT is a report, an empty CONFIG is an answer). The
           caps table here is empty, so asking for capabilities alone is a VERSION frame with no
           pairs in it -- not silence, which a manager cannot tell from a node that is gone. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, MASK(IOTDATA_NODE_VERSION_CAPABILITIES), 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u;
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a rule asking only for capabilities this node has none of still fires");
        CHECK(last_only(IOTDATA_NODE_TLV_VERSION, 0), "and the answer is an EMPTY version report, not silence");

        /* THE OTHER SUBJECT WHOSE SELECTION WAS ALREADY A KEY LIST, which needed no new code at
           all -- only the projection. `station` without the schedule behind it is the
           commissioning question, and it is two bytes of value instead of a frame of rules. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_SETTINGS, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, MASK(IOTDATA_NODE_SETTINGS_STATION), 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u;
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a SETTINGS rule narrowed to the station fires");
        CHECK(last_only(IOTDATA_NODE_TLV_SETTINGS, KEYBIT(IOTDATA_NODE_SETTINGS_STATION)), "and carries the station alone -- no rules, and no TOTAL, which belongs to them");

        /* AND A SCOPE THAT IS NOT A KEY WINDOW STILL TRAVELS AS A SCOPE BYTE. STATUS keeps its
           group vocabulary, because its groups are coarser than its keys and a rule narrows by a
           subject's COARSEST selector -- so this is the behaviour that must NOT have changed. */
        node_fresh();
        rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_AT_STARTUP, 0, (uint16_t)IOTDATA_NODE_STATUS_SCOPE_NODE, 0);
        BEGIN(now);
        now += OFFSET_MS + 1000u;
        CHECK(iotdata_node_schedule_tick(&g_node, now), "a STATUS rule scoped to the node group fires");
        CHECK(last_has(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_STATUS_UPTIME_S), "and the group arrived, read as a scope and not as key 0x01");

        /* THE PROJECTION ITSELF, against the three shapes it has to tell apart -- asserted directly
           as well as through the frames above, because the frames can only show the cases this
           node happens to be able to build. The key numbers past VERSION's own six are deliberate:
           what is under test is the WINDOW, and the window has to reach keys no subject here has. */
        uint8_t sel[IOTDATA_NODE_SELECT_KEYS_MAX];
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, MASK(IOTDATA_NODE_VERSION_IMAGE), sel, (uint8_t)sizeof(sel)) == 1 && sel[0] == IOTDATA_NODE_VERSION_IMAGE, "a window at base 0 projects bit N to key N, as a bare mask did");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0, sel, (uint8_t)sizeof(sel)) == 0, "a mask of zero projects to no selection, which is everything");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x00FFu, sel, (uint8_t)sizeof(sel)) == 8 && sel[0] == 0x00u && sel[7] == 0x07u, "and a full mask is eight keys, which fits the buffer exactly");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x00FFu, sel, 7u) == 0, "a selection that would not fit is not TRUNCATED: a shorter question is a different one");
        /* THE BASE IS THE WHOLE POINT OF THE SECOND BYTE: a mask anchored at key 0 could name no
           key past 0x0F, and every key CONFIG actually has is 0x80 or above. */
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x5103u, sel, (uint8_t)sizeof(sel)) == 2 && sel[0] == 0x51u && sel[1] == 0x52u, "a base reaches keys a zero-anchored mask never could");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x8001u, sel, (uint8_t)sizeof(sel)) == 1 && sel[0] == 0x80u, "including the first PROPRIETARY key, which is where a vendor subject starts");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x4000u, sel, (uint8_t)sizeof(sel)) == 0, "a base with an empty mask is still `everything', said redundantly");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0xFF02u, sel, (uint8_t)sizeof(sel)) == 0, "and a window running off the end of the key space sends NOTHING rather than wrapping");
        /* THE ONE RANGE WHOSE READING CHANGED, pinned so it cannot change back by accident: 0x0100
           was `key 8' under the bare mask and is `base 1, empty mask' now. No subject has a key 8. */
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x0100u, sel, (uint8_t)sizeof(sel)) == 0, "the old `bit 8' value reads as a base with no mask: everything, not key 8");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_STATUS, (uint16_t)IOTDATA_NODE_STATUS_SCOPE_MESH, sel, (uint8_t)sizeof(sel)) == 1 && sel[0] == IOTDATA_NODE_STATUS_SCOPE_MESH, "a scope byte projects to itself");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_STATUS, 0x0100u, sel, (uint8_t)sizeof(sel)) == 0, "and a scope too wide for the byte sends NOTHING rather than its low eight bits");
        CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_RECEIVE, 300u, sel, (uint8_t)sizeof(sel)) == 0, "RECEIVE's window is a magnitude and projects to nothing at all (E3)");
#undef MASK
    }

    /* ------------------------------------------------------------------------------------- */

    printf("\nthe startup offset: a window, mixed, and every node somewhere inside it\n");
    {
        const uint32_t window = (uint32_t)IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP_BACKOFF_MS;
        CHECK(window > 0u, "there is a startup window to spread a fleet across");

        /* IT IS PURE, so the same station and entropy give the same place every time -- which is
           what lets a test ask without a clock and a console say why nothing has gone out yet. */
        CHECK(iotdata_node_schedule_offset_ms(0x537u, 7u) == iotdata_node_schedule_offset_ms(0x537u, 7u), "the offset is deterministic");
        CHECK(iotdata_node_schedule_offset_ms(0x537u, 7u) < window, "and lands inside the window");
        CHECK(iotdata_node_schedule_offset_ms(0u, 0u) < window, "so does the degenerate case of no station and no entropy");
        CHECK(iotdata_node_schedule_offset_ms(0xFFFFu, 0xFFFFFFFFu) < window, "and so does the widest input there is");

        /* THE STATION IS MIXED AND NOT USED, which is the whole point: a bench of three
           consecutive nodes must not be spread by three milliseconds. */
        const uint32_t a0 = iotdata_node_schedule_offset_ms(100u, 0u);
        const uint32_t a1 = iotdata_node_schedule_offset_ms(101u, 0u);
        const uint32_t a2 = iotdata_node_schedule_offset_ms(102u, 0u);
        CHECK(a0 != a1 && a1 != a2 && a0 != a2, "three adjacent stations get three different places");
        {
            /* and they are SPREAD, not merely different: the three must not sit within a second of
               each other, which is the collision the window exists to prevent */
            uint32_t lo = a0, hi = a0;
            if (a1 < lo)
                lo = a1;
            if (a2 < lo)
                lo = a2;
            if (a1 > hi)
                hi = a1;
            if (a2 > hi)
                hi = a2;
            CHECK(hi - lo > 1000u, "AND THEY ARE SPREAD, not adjacent: the mix is doing work");
        }

        /* A WHOLE FLEET lands inside the window, and uses a decent part of it. */
        {
            uint32_t lo = UINT32_MAX, hi = 0;
            bool inside = true;
            for (uint16_t st = 1u; st < 200u; st++) {
                const uint32_t o = iotdata_node_schedule_offset_ms(st, 0u);
                if (o >= window)
                    inside = false;
                if (o < lo)
                    lo = o;
                if (o > hi)
                    hi = o;
            }
            CHECK(inside, "two hundred stations all land inside the window");
            CHECK(hi - lo > window / 2u, "and between them use more than half of it, rather than bunching");
        }
    }

    printf("\nthe limits: a slot index at the top of the bitmap, and a clock that wraps\n");
    {
        /* THE PENDING BITMAP is indexed by slot = report_index * RULES_MAX + rule_index, so the
           widest slot the table can produce must still land inside it. Getting this wrong writes
           past the end of a member of iotdata_node_t. */
        const uint8_t widest = _iotdata_node_sched_slot((uint8_t)(IOTDATA_NODE_SETTINGS_REPORT_MAX - 1u), (uint8_t)(IOTDATA_NODE_SETTINGS_RULES_MAX - 1u));
        iotdata_node_t b;
        iotdata_node_init(&b, 1u, NULL, 0u);
        CHECK((size_t)widest / 32u < sizeof(b.sched_pending) / sizeof(b.sched_pending[0]), "THE WIDEST SLOT the rule table can produce still fits the pending bitmap");
        CHECK((size_t)widest / 32u < sizeof(b.sched_stamped) / sizeof(b.sched_stamped[0]), "and the stamped bitmap");
        /* and the bit really is independent of its neighbours */
        _iotdata_node_sched_pend(&b, widest, true);
        CHECK(_iotdata_node_sched_pending(&b, widest), "the top bit sets");
        CHECK(!_iotdata_node_sched_pending(&b, (uint8_t)(widest - 1u)), "without disturbing the one below it");
        _iotdata_node_sched_pend(&b, widest, false);
        CHECK(!_iotdata_node_sched_pending(&b, widest), "and clears again");
        /* THE BITMAP IS EXACTLY FULL AT THE DEFAULT TABLE SIZES: 16 report slots x 2 rules = 32
         * slots in exactly one 32-bit word, so `slot / 32u` always selects word 0 and THE
         * MULTI-WORD INDEXING IS DEAD CODE in the default build. That was found by breaking it --
         * replacing the index with a literal 0 changed nothing, because nothing could tell.
         *
         * So the second build of this suite widens the table (see the Makefile), which is the only
         * way either word index is exercised at all. The relationship itself is asserted here in
         * both builds, so a table that grows past the bitmap fails rather than corrupts. */
        const size_t words = sizeof(b.sched_pending) / sizeof(b.sched_pending[0]);
        CHECK(words == ((size_t)IOTDATA_NODE_SETTINGS_REPORT_MAX * IOTDATA_NODE_SETTINGS_RULES_MAX + 31u) / 32u, "the bitmap is exactly as many words as the rule table needs");
        CHECK((size_t)widest / 32u == words - 1u, "and the widest slot lands in its last word, so none of it is wasted and none is missing");

        if (words > 1u) {
            /* SLOTS EITHER SIDE OF A WORD BOUNDARY, which is where an off-by-one in the word index
               shows up -- and the only assertion in this file that needs more than one word. */
            _iotdata_node_sched_pend(&b, 31u, true);
            _iotdata_node_sched_pend(&b, 32u, true);
            CHECK(_iotdata_node_sched_pending(&b, 31u), "the last slot of word 0 is set");
            CHECK(_iotdata_node_sched_pending(&b, 32u), "AND THE FIRST OF WORD 1, which only a correct word index can distinguish");
            _iotdata_node_sched_pend(&b, 31u, false);
            CHECK(!_iotdata_node_sched_pending(&b, 31u), "clearing the first leaves it clear");
            CHECK(_iotdata_node_sched_pending(&b, 32u), "and does NOT disturb the one across the boundary");
            _iotdata_node_sched_pend(&b, 32u, false);
            CHECK(!_iotdata_node_sched_pending(&b, 32u), "and it clears from its own word too");
        } else
            printf("  (one bitmap word at these table sizes: the word index is exercised by the wide build)\n");

        /* THE DERIVED CLOCK ACROSS A PLATFORM WRAP. The subtraction is unsigned, so 49.7 days of
           uptime is a span and not a jump backwards -- and a span over 0x7FFFFFFF is read as the
           platform clock having RESTARTED (a deep sleep), which is a different thing entirely. */
        iotdata_node_t w;
        iotdata_node_init(&w, 1u, NULL, 0u);
        CHECK(_iotdata_node_sched_now(&w, 0xFFFFFF00u) == 0u, "the first reading starts the derived clock at zero, whatever the platform says");
        CHECK(_iotdata_node_sched_now(&w, 0xFFFFFF00u + 1000u) == 1000u, "a second later is a second later");
        CHECK(_iotdata_node_sched_now(&w, (uint32_t)(0xFFFFFF00u + 1000u + 500u)) == 1500u, "AND SO IS A SPAN THAT CROSSES THE WRAP, rather than 49 days");
        /* a reading that goes backwards by more than half the range is a restart, not a span */
        const uint32_t before_restart = _iotdata_node_sched_now(&w, 100u);
        CHECK(before_restart == 1500u, "a platform clock that restarted adds nothing: the sleep was accounted before we went down");

        /* AND A SLEEP TOLD TO THE SCHEDULE is added on top of it. */
        iotdata_node_schedule_elapsed(&w, 60000u);
        CHECK(_iotdata_node_sched_now(&w, 100u) == 61500u, "a declared sleep is added to the derived clock");
    }

    /* ------------------------------------------------------------------------------------- */
    /* NULL: every pointer, on every function that takes one, other than the context pointer, which is always asserted
     */
    printf("\nevery pointer may be NULL, and the node pointer threads through all of it\n");
    {
        {
            const iotdata_node_settings_rule_t r = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 5u };
            iotdata_node_t q;
            iotdata_node_init(&q, 1u, NULL, 0u);
            CHECK(_iotdata_node_sched_due_in(&q, 0u, 0u, NULL, 0u) == UINT32_MAX, "a rule that is not there is never due");
            CHECK(_iotdata_node_sched_due_in(&q, 0u, 0u, &r, 0u) != UINT32_MAX, "while a real one is");
        }
        {
            uint8_t sel[4];
            CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x0008u, NULL, 4u) == 0u, "a projection with nowhere to write selects nothing");
            CHECK(_iotdata_node_sched_select(IOTDATA_NODE_TLV_VERSION, 0x0008u, sel, 0u) == 0u, "and so does one with no room");
        }

        /* THE TWO CONFIGURATIONS: no settings, and no emitter of its own. */
        iotdata_node_t c;
        iotdata_node_init(&c, 1u, NULL, 0u);
        iotdata_node_schedule_attach(&c, NULL, NULL, NULL);
        iotdata_node_schedule_begin(&c, 0u, 0u);
        CHECK(!iotdata_node_schedule_tick(&c, 10u * 3600u * 1000u), "a node with NO SETTINGS ticks for ten hours and does nothing: that is a configuration, not a fault");
        CHECK(!iotdata_node_schedule_due(&c, 10u * 3600u * 1000u), "and never says it is due");
        CHECK(!iotdata_node_schedule_wants(&c, IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TRIGGER_AT_STARTUP), "and wants nothing");
    }

    /* ------------------------------------------------------------------------------------- */
    /* THE ONE NOTIFIER NOTHING TESTED: iotdata_node_status_persist_tick().
     *
     * Zero suite references and three production callers -- the template, the relay and the gateway
     * (doc/node.md finding 29). It is the periodic state-health sample, and what makes it worth an
     * assertion is the failure mode: if it stops noticing, nothing announces that, and the loss
     * surfaces a reboot later as "my settings did not persist". The three properties below are the
     * ones its own comment claims, and none of them was being held to anything.
     */
    printf("\nthe persistence threshold: sampled once a pass, announced only when it MOVES\n");
    {
        node_fresh();
        CHECK(rule(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_CHANGE, 1u, 0u, 0u), "STATUS watches for changes");
        BEGIN(now);

        /* A STORE THAT IS THERE AND FITS. The datastore pointer is all the state layer needs to be
           asked the question -- nothing is written here, because the sample is a COMPARISON between
           what the state holds and what the store would take, which is why it is a sample and not a
           callback: there is no moment anybody could call us at. */
        datastore_t ds;
        memset(&ds, 0, sizeof(ds));
        iotdata_node_state_t state;
        iotdata_node_state_init(&state, &ds, "persist-tick");

        /* THE FIRST SAMPLE IS NOT A CHANGE: a node that comes up unable to persist has not just
           become unable to, and a boot is not an event. Asserted by the SILENCE after a tick that
           certainly ran the comparison -- the state's own `status_persist_known` is what proves the
           sample happened rather than the function having returned early. */
        now += 60000u;
        iotdata_node_status_persist_tick(&g_node, &state, now);
        CHECK(g_node.status_persist_known, "the first pass takes the sample");
        CHECK(g_node.status_persist_last == (uint8_t)IOTDATA_NODE_STATUS_PERSIST_OK, "and a store that is there and fits reads as OK");
        sink_reset();
        CHECK(run(&now, 180000u, 1000u) == 0u, "and says nothing: the first sample is not a change");

        /* A FAILED WRITE MOVES IT, and that is one notification, scoped to the group the fact lives
           in rather than to every table the node keeps. */
        state.stat_failed = 1u;
        now += 1000u;
        iotdata_node_status_persist_tick(&g_node, &state, now);
        CHECK(g_node.status_persist_last == (uint8_t)IOTDATA_NODE_STATUS_PERSIST_FAILING, "a failed write moves the level to FAILING");
        sink_reset();
        CHECK(run(&now, 180000u, 1000u) == 1u, "which is announced: one STATUS report, unasked");
        CHECK(sink_count(IOTDATA_NODE_TLV_STATUS) == 1u, "and it is a STATUS report and nothing else");

        /* AND IT DOES NOT REPEAT. The level is still FAILING on every pass afterwards, and a level
           that has not moved is not news -- which is the whole reason this holds `last` at all. */
        for (int i = 0; i < 5; i++) {
            now += 1000u;
            iotdata_node_status_persist_tick(&g_node, &state, now);
        }
        sink_reset();
        CHECK(run(&now, 300000u, 1000u) == 0u, "a level that stays put is announced once and not again");

        /* AND NO STORE AT ALL IS A LEVEL LIKE ANY OTHER, not an error: a simulator with nowhere to
           persist reports NONE, and moving to it is as much news as moving away from it. */
        iotdata_node_state_t nowhere;
        iotdata_node_state_init(&nowhere, NULL, "persist-tick");
        now += 1000u;
        iotdata_node_status_persist_tick(&g_node, &nowhere, now);
        CHECK(g_node.status_persist_last == (uint8_t)IOTDATA_NODE_STATUS_PERSIST_NONE, "a node with no store reads as NONE");
        sink_reset();
        CHECK(run(&now, 180000u, 1000u) == 1u, "and losing the store is announced too");
    }

    printf("\n%s\n", fails == 0 ? "all ok" : "FAILED");
    return fails == 0 ? 0 : 1;
}
