// test_node_sensor_mask.c - the two sensor masks and how they compose.
//
// The module is four constants and two pure functions, so there is nothing to fake and no clock to
// drive: every case here is one call. What makes it worth a suite of its own is that this is the
// ONE part of two applications' sensor handling that an operator can get wrong from the far side of
// a radio link -- the rest needs an i2c bus and an ESP32 and cannot be compiled here at all.
//
// AND WHAT IT PINS IS THE ASYMMETRY. A request of 0 means "everything"; a policy of 0 means
// "unconstrained" because only a node without a policy row can produce one, and a policy row's own
// range forbids 0 so that nobody can configure a node silent. Those two zeroes look identical in a
// byte and mean different things, and a future simplification that "tidied" them into one rule
// would pass a suite that only ever tested one of them. So both are here, next to each other.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "iotdata_node_sensor_mask.h"

/* --- harness ---------------------------------------------------------------------------------- */

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define ENV  IOTDATA_NODE_SENSOR_MASK_ENVIRONMENT
#define SOL  IOTDATA_NODE_SENSOR_MASK_SOLAR
#define BOTH IOTDATA_NODE_SENSOR_MASK_ALL

/* both fitted unless a case says otherwise, which is the bench */
static bool rq(const uint8_t request, const uint8_t policy, bool *const e, bool *const s) {
    return iotdata_node_sensor_mask_resolve(request, policy, true, true, e, s);
}

int main(void) {
    bool e = false, s = false;

    printf("the bits themselves\n");
    CHECK(ENV == 0x01u, "environment is bit 0");
    CHECK(SOL == 0x02u, "solar is bit 1");
    CHECK(BOTH == 0x03u, "and ALL is the two of them");
    CHECK(IOTDATA_NODE_SENSOR_MASK_KNOWN == BOTH, "nothing else is known");

    printf("\na request, with no policy in the way\n");
    CHECK(rq(ENV, 0u, &e, &s) && e && !s, "environment alone");
    CHECK(rq(SOL, 0u, &e, &s) && !e && s, "solar alone");
    CHECK(rq(BOTH, 0u, &e, &s) && e && s, "both named");
    CHECK(rq(0u, 0u, &e, &s) && e && s, "and an ABSENT request is both: zero is all");

    printf("\nthe policy bounds the request, which is the composition rule\n");
    CHECK(rq(BOTH, ENV, &e, &s) && e && !s, "asking for both under an environment-only policy gives environment");
    CHECK(rq(BOTH, SOL, &e, &s) && !e && s, "and the mirror of it");
    CHECK(rq(0u, ENV, &e, &s) && e && !s, "a bare request is bounded too -- 'all' means all the policy allows");
    CHECK(rq(ENV, ENV, &e, &s) && e && !s, "asking for exactly what is allowed");
    CHECK(rq(BOTH, BOTH, &e, &s) && e && s, "and a policy of both constrains nothing");

    printf("\nthe one refusal: asked for, and not permitted\n");
    CHECK(!rq(SOL, ENV, &e, &s), "solar under an environment-only policy is refused");
    CHECK(!e && !s, "and neither want is set on a refusal");
    CHECK(!rq(ENV, SOL, &e, &s), "the mirror of it");
    /* THIS IS THE CASE THE WHOLE DESIGN TURNS ON. If the two masks were OR'd, or if the request
       overrode the policy, this call would succeed -- so it is the one assertion that would catch a
       silent change of mind about composition. */
    CHECK(!rq(SOL, ENV, &e, &s), "a request can never exceed the policy");

    printf("\nunknown bits are dropped, not refused -- as long as something survives\n");
    CHECK(rq((uint8_t)(ENV | 0xF0u), 0u, &e, &s) && e && !s, "an unknown bit beside a known one is ignored");
    CHECK(rq((uint8_t)(BOTH | 0xFCu), 0u, &e, &s) && e && s, "and beside both");
    CHECK(!rq(0xF0u, 0u, &e, &s), "but a request of ONLY unknown bits is the refusal");
    CHECK(rq((uint8_t)(SOL | 0xF0u), ENV, &e, &s) == false, "unknown bits do not rescue a disallowed request");
    CHECK(rq((uint8_t)(BOTH | 0xF0u), ENV, &e, &s) && e && !s, "and do not widen an allowed one");

    printf("\nthe policy's own unknown bits are masked off the same way\n");
    CHECK(rq(0u, (uint8_t)(ENV | 0xF0u), &e, &s) && e && !s, "a policy carrying junk still only permits what it names");
    CHECK(!rq(SOL, (uint8_t)(ENV | 0xF0u), &e, &s), "and junk in the policy does not permit solar");

    printf("\nnothing fitted is a different fact from nothing asked for\n");
    CHECK(!iotdata_node_sensor_mask_resolve(0u, 0u, false, false, &e, &s), "no device fitted: nothing to ask for");
    CHECK(!iotdata_node_sensor_mask_resolve(BOTH, 0u, false, false, &e, &s), "naming both does not conjure them");
    CHECK(!e && !s, "and nothing is wanted");
    /* ONE FITTED IS NOT A CONSTRAINT ON THE MASK, deliberately: a bit naming an absent device is
       answered by the frame's absent bundle, not by a refusal here. So the want comes back TRUE for
       a device that is not there, and the read path finds nothing and says so. */
    CHECK(iotdata_node_sensor_mask_resolve(SOL, 0u, true, false, &e, &s) && s, "solar asked for with no solar device is still 'wanted'");
    CHECK(iotdata_node_sensor_mask_resolve(0u, 0u, true, false, &e, &s) && e && s, "and a bare request wants both even with one fitted");

    printf("\nthe cadence predicate, which has no request to weigh\n");
    CHECK(iotdata_node_sensor_mask_permits(BOTH, ENV), "both permits environment");
    CHECK(iotdata_node_sensor_mask_permits(BOTH, SOL), "both permits solar");
    CHECK(iotdata_node_sensor_mask_permits(ENV, ENV), "environment permits environment");
    CHECK(!iotdata_node_sensor_mask_permits(ENV, SOL), "and forbids solar");
    CHECK(!iotdata_node_sensor_mask_permits(SOL, ENV), "the mirror of it");
    CHECK(iotdata_node_sensor_mask_permits(0u, ENV) && iotdata_node_sensor_mask_permits(0u, SOL), "a policy of 0 permits everything: only a node with no row has one");
    CHECK(iotdata_node_sensor_mask_permits((uint8_t)(ENV | 0xF0u), ENV), "junk bits do not change what a policy permits");
    CHECK(!iotdata_node_sensor_mask_permits((uint8_t)(ENV | 0xF0u), SOL), "nor what it forbids");

    printf("\nthe two functions agree with each other, for every policy a row can hold\n");
    /* THE ROW'S RANGE IS 1..3, so these are all of them. resolve() with a bare request and
       permits() answer the same question from the two call sites that exist -- the trigger and the
       cadence -- and a frame built one way and a frame built the other must carry the same bundles
       or an operator comparing them is being lied to by one of them. */
    for (uint8_t policy = 1u; policy <= BOTH; policy++) {
        bool re = false, rs = false;
        const bool any = iotdata_node_sensor_mask_resolve(0u, policy, true, true, &re, &rs);
        CHECK(any, "every policy a row can hold permits something");
        CHECK(re == iotdata_node_sensor_mask_permits(policy, ENV), "resolve and permits agree on environment");
        CHECK(rs == iotdata_node_sensor_mask_permits(policy, SOL), "resolve and permits agree on solar");
    }

    printf("\n%s\n", fails == 0 ? "all ok" : "FAILED");
    return fails == 0 ? 0 : 1;
}
