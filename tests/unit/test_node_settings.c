//
// test_node_settings.c - the protocol's own settings: the rule table, its text form, and its wire
// form, driven through the module's OWN API rather than through a console.
//
// WHY THIS EXISTS SEPARATELY. Until 2026-11-26 this header -- a thousand lines, and the thing every
// report's timing comes out of -- had no suite of its own. It was exercised only sideways: through
// `sett` in test_node_console_settings.c and through the rule table in test_node_schedule.c. Both
// are real coverage and neither reaches the module's contracts directly, so what is here is
// deliberately the part those two cannot see:
//
//   * THE VALIDITY PREDICATES at their exact edges, which are policy and not type limits
//   * THE ROUND TRIP: a rule list formatted, parsed back, and formatted again unchanged
//   * THE DIRTY MASK, which is the scheduler contract and says WHICH subject moved
//   * REPLACEMENT SEMANTICS: a write replaces a subject's list, and an empty list is a value
//   * THE WIRE FORM, including the rule that a subject with nothing scheduled is not sent
//   * boundary and NULL groups, per module
//
// THE TWO CAPS ARE THE INTERESTING POLICY HERE, and they guard opposite mistakes: the interval's
// cap stops a node being put BEYOND REACH by a mistyped OTA, and the window's cap stops one being
// left AWAKE on a battery. They are asserted at the byte, because "refused rather than clamped" is
// only true if the refusal happens on the right side of the line.
//

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_config.h"
#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
#include "iotdata_node_partial.h"
#include "device/d_format.h"
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_state.h"
#include "iotdata_node_settings.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* A bare strcmp against NULL faults, which turns a failed assertion into a crash with no line
   number -- the same helper, for the same reason, as in test_node_utils.c. */
static bool streq(const char *const a, const char *const b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

#define STATION   0x537
#define RULES_MAX ((uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)

static iotdata_node_settings_t s;

static void fresh(void) {
    iotdata_node_settings_defaults(&s, STATION);
    (void)iotdata_node_settings_dirty_take(); /* seeding moves everything; start each group clean */
}

/* ------------------------------------------------------------------------------------------- */

static void test_validity(void) {
    printf("\nthe two caps, which guard opposite mistakes, at the exact byte\n");

    /* THE INTERVAL: 0 is legal and means "never open a window" -- a decision someone makes on
       purpose. The cap is a week, so a mistyped OTA is something you can wait out rather than a
       visit with a programmer. */
    CHECK(iotdata_node_settings_interval_is_valid(0u), "an interval of zero is LEGAL: it means never, and that is a decision");
    CHECK(iotdata_node_settings_interval_is_valid(1u), "a minute is fine");
    CHECK(iotdata_node_settings_interval_is_valid((uint16_t)IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX), "a week exactly is the largest allowed");
    CHECK(!iotdata_node_settings_interval_is_valid((uint16_t)IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX + 1u), "ONE MINUTE MORE is refused -- the cap is the reachability of the node");
    CHECK(!iotdata_node_settings_interval_is_valid(0xFFFFu), "and so is the widest value the type can hold");
    CHECK((uint16_t)IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX == 10080u, "the cap is a week in minutes, which is what the header says it is");

    /* THE WINDOW: 0 is NOT a decision here, because on the wire 0 means "unstated" and a holder
       reads that as the system default -- so a node storing 0 would advertise a window it is not
       actually awake for. That asymmetry with the interval is the point. */
    CHECK(!iotdata_node_settings_window_is_valid(0u), "a window of zero is REFUSED, unlike an interval of zero: on the wire 0 means unstated");
    CHECK(iotdata_node_settings_window_is_valid(1u), "one second is a window, short though it is");
    CHECK(iotdata_node_settings_window_is_valid((uint16_t)IOTDATA_NODE_SETTINGS_WINDOW_S_MAX), "an hour exactly is the longest allowed");
    CHECK(!iotdata_node_settings_window_is_valid((uint16_t)IOTDATA_NODE_SETTINGS_WINDOW_S_MAX + 1u), "ONE SECOND MORE is refused -- the cap is the battery");
    CHECK(!iotdata_node_settings_window_is_valid(0xFFFFu), "and so is 18 hours, which is what a slipped digit buys");
    CHECK((uint16_t)IOTDATA_NODE_SETTINGS_WINDOW_S_MAX == 3600u, "the cap is an hour in seconds");
}

/* ------------------------------------------------------------------------------------------- */

static void test_seeding(void) {
    printf("\nseeding is DENSE: every reportable subject gets a record, so absent and never differ\n");
    fresh();

    CHECK(iotdata_node_settings_station(&s) == STATION, "the station is seeded, not deferred");

    /* DENSE means every reportable subject has a record. That is what makes "nothing was
       configured" and "configured to report never" the same unambiguous thing. */
    unsigned reportable = 0, found = 0;
    for (unsigned t = 0; t < (unsigned)IOTDATA_NODE_TLV_SYSTEM_COUNT; t++)
        if (iotdata_node_tlv_is_reportable((uint8_t)t)) {
            reportable++;
            if (iotdata_node_settings_report_find(&s, (uint8_t)t) != NULL)
                found++;
        }
    CHECK(reportable > 0u, "there are reportable subjects to seed");
    CHECK(found == reportable, "and every one of them has a record after seeding");

    /* A SUBJECT THAT IS NOT REPORTABLE HAS NO SCHEDULE -- nobody can ask for it, so a rule for it
       would be a row that can never fire. */
    CHECK(!iotdata_node_settings_subject_ok(IOTDATA_NODE_TLV_DISCRIMINATOR), "the discriminator is not a subject a schedule can name");

    /* THE DEFAULT SCHEDULE, which the header states in words: VERSION and VARIANT at startup,
       STATUS on a six-hour period, and RECEIVE's window on the same six hours. */
    CHECK(iotdata_node_settings_at_startup(&s, IOTDATA_NODE_TLV_VERSION), "VERSION reports at startup by default");
    CHECK(iotdata_node_settings_at_startup(&s, IOTDATA_NODE_TLV_VARIANT), "and so does VARIANT");
    CHECK(iotdata_node_settings_period_s(&s, IOTDATA_NODE_TLV_STATUS) == 6u * 3600u, "STATUS reports on a six-hour period");
    CHECK(iotdata_node_settings_window_s(&s) > 0u, "and the receive window has a length");
    CHECK(iotdata_node_settings_interval_s(&s) > 0u, "and a cadence");

    /* RECEIVE'S RULE *IS* THE WINDOW SPECIFICATION, which is the normalisation this header went
       through: the period is how often the window opens and the scope is how long it stays open.
       So the two accessors must agree with the rule, or there are two vocabularies again. */
    const iotdata_node_settings_rule_t *const rr = iotdata_node_settings_rule_of(&s, IOTDATA_NODE_TLV_RECEIVE, IOTDATA_NODE_TRIGGER_ON_PERIOD);
    CHECK(rr != NULL, "RECEIVE has an on-period rule");
    if (rr != NULL) {
        CHECK(iotdata_node_settings_window_s(&s) == rr->scope, "window_s IS that rule's scope, not a field of its own");
        CHECK(iotdata_node_settings_interval_s(&s) == (uint32_t)rr->period_m * 60u, "and interval_s IS its period, in seconds");
    }
}

/* ------------------------------------------------------------------------------------------- */

static void test_rules_set(void) {
    printf("\na write REPLACES a subject's list, and an empty list is a value rather than a gap\n");
    fresh();

    const iotdata_node_settings_rule_t two[2] = {
        { .trigger = IOTDATA_NODE_TRIGGER_AT_STARTUP, .period_m = 0u, .scope = 0u, .specific = 0u },
        { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 5u, .scope = 0u, .specific = 0u },
    };
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, two, 2u), "two rules are accepted");
    CHECK(iotdata_node_settings_rule_count(&s, IOTDATA_NODE_TLV_STATUS) == 2u, "and both are there");
    CHECK(iotdata_node_settings_at_startup(&s, IOTDATA_NODE_TLV_STATUS), "the first one reads back");
    CHECK(iotdata_node_settings_period_s(&s, IOTDATA_NODE_TLV_STATUS) == 300u, "and the second, in seconds");

    /* REPLACE, NOT MERGE. Writing one rule leaves one rule, not one plus whatever was there. */
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, two, 1u), "writing one rule is accepted");
    CHECK(iotdata_node_settings_rule_count(&s, IOTDATA_NODE_TLV_STATUS) == 1u, "AND REPLACES the list rather than adding to it");
    CHECK(iotdata_node_settings_period_s(&s, IOTDATA_NODE_TLV_STATUS) == 0u, "so the period that was there is gone");

    /* AN EMPTY LIST IS THE ONLY WAY TO SAY "NEVER", since leaving a subject out of a write means
       "do not touch it". */
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, NULL, 0u), "an empty list is a legitimate assignment");
    CHECK(iotdata_node_settings_rule_count(&s, IOTDATA_NODE_TLV_STATUS) == 0u, "and means this subject now reports never");
    CHECK(iotdata_node_settings_report_find(&s, IOTDATA_NODE_TLV_STATUS) != NULL, "the RECORD is still there, though: dense seeding is not undone by an empty list");

    /* MORE RULES THAN THERE ARE SLOTS is refused whole, not truncated. */
    iotdata_node_settings_rule_t many[RULES_MAX + 1u];
    for (uint8_t i = 0; i <= RULES_MAX; i++)
        many[i] = (iotdata_node_settings_rule_t){ .trigger = IOTDATA_NODE_TRIGGER_AT_STARTUP };
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, many, RULES_MAX), "exactly RULES_MAX rules fit");
    CHECK(!iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, many, (uint8_t)(RULES_MAX + 1u)), "ONE MORE is refused rather than silently dropped");
    CHECK(iotdata_node_settings_rule_count(&s, IOTDATA_NODE_TLV_STATUS) == RULES_MAX, "and the refusal changed nothing");

    /* AN INVALID RULE REFUSES THE WHOLE WRITE, so a list is never half-applied. */
    const iotdata_node_settings_rule_t bad[2] = {
        { .trigger = IOTDATA_NODE_TRIGGER_AT_STARTUP },
        { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = (uint16_t)(IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX + 1u) },
    };
    CHECK(!iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_VERSION, bad, 2u), "a list whose SECOND rule is invalid is refused");
    CHECK(iotdata_node_settings_rule_count(&s, IOTDATA_NODE_TLV_VERSION) == 1u, "and the FIRST one was not applied either: a list goes in whole or not at all");

    /* A NONE TRIGGER IS NOT A RULE. It is the table's own terminator, so accepting one as a
       written rule would make a list that reads as shorter than it is. */
    const iotdata_node_settings_rule_t none = { .trigger = IOTDATA_NODE_TRIGGER_NONE };
    CHECK(!iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, &none, 1u), "a NONE trigger is refused: it is the terminator, not a rule");

    /* RECEIVE IS THE ONE SUBJECT WITH AN EXTRA RULE, because its scope is a window length and 0
       would advertise a window the node is not awake for. */
    const iotdata_node_settings_rule_t recv_zero = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 60u, .scope = 0u };
    CHECK(!iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_RECEIVE, &recv_zero, 1u), "RECEIVE refuses an on-period rule with no window length");
    const iotdata_node_settings_rule_t recv_ok = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 60u, .scope = 5u };
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_RECEIVE, &recv_ok, 1u), "and accepts the same rule with one");
    /* THE SAME ZERO IS FINE ON ANY OTHER SUBJECT, where scope means something else entirely. */
    const iotdata_node_settings_rule_t other_zero = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 60u, .scope = 0u };
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, &other_zero, 1u), "while STATUS takes a zero scope happily: there it means 'every group'");

    /* A SUBJECT NOTHING CAN REPORT has no schedule to write. */
    CHECK(!iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_DISCRIMINATOR, two, 1u), "a non-reportable subject cannot be scheduled");

    /* rule_at WALKS THE LIST and stops at its end rather than running off it. */
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, two, 2u), "two rules again");
    CHECK(iotdata_node_settings_rule_at(&s, IOTDATA_NODE_TLV_STATUS, 0u) != NULL, "index 0 is a rule");
    CHECK(iotdata_node_settings_rule_at(&s, IOTDATA_NODE_TLV_STATUS, 1u) != NULL, "and so is index 1");
    CHECK(iotdata_node_settings_rule_at(&s, IOTDATA_NODE_TLV_STATUS, 2u) == NULL, "index 2 is past the end and says so");
    CHECK(iotdata_node_settings_rule_at(&s, IOTDATA_NODE_TLV_STATUS, 0xFFu) == NULL, "and so is an absurd index");
    CHECK(iotdata_node_settings_rule_of(&s, IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_EVENT) == NULL, "a trigger the subject has no rule for is absent, not a zeroed rule");
}

/* ------------------------------------------------------------------------------------------- */

/* THE SCHEDULER CONTRACT. The mask says WHICH subject moved, and that is not tidiness: the
 * scheduler's timing state is a parallel array indexed by a subject's POSITION, so a write
 * REASSIGNS the rules at those positions and a brand-new rule would otherwise inherit the clock,
 * the pending bit and the spent retries of whatever sat there. Seen on the bench -- a STATUS period
 * written down from six hours to two fired at once, off a stamp left over from boot. */
static void test_dirty_mask(void) {
    printf("\nthe dirty mask names WHICH subject moved, which is what gives a new rule a fresh clock\n");
    fresh();

    CHECK(iotdata_node_settings_dirty_take() == 0u, "nothing is dirty to begin with");

    const iotdata_node_settings_rule_t r = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 2u };
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, &r, 1u), "write a STATUS rule");
    const uint32_t m = iotdata_node_settings_dirty_take();
    CHECK((m & (1u << IOTDATA_NODE_TLV_STATUS)) != 0u, "STATUS's own bit is set");
    CHECK((m & (1u << IOTDATA_NODE_TLV_VERSION)) == 0u, "AND VERSION'S IS NOT -- a mask, not a boolean, so only the rule that changed gets a new clock");

    /* READ AND CLEAR, because a notification taken twice is a report sent twice. */
    CHECK(iotdata_node_settings_dirty_take() == 0u, "taking the mask CLEARS it");

    /* AN IDENTICAL WRITE IS NOT A CHANGE. Without this, a manager re-sending the schedule it
       already set would restart every clock it mentioned. */
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, &r, 1u), "writing the very same rule again succeeds");
    CHECK(iotdata_node_settings_dirty_take() == 0u, "AND MARKS NOTHING DIRTY: re-sending a schedule must not restart its clocks");

    /* A REFUSED WRITE MARKS NOTHING EITHER. */
    const iotdata_node_settings_rule_t bad = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = (uint16_t)(IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX + 1u) };
    CHECK(!iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, &bad, 1u), "an invalid write is refused");
    CHECK(iotdata_node_settings_dirty_take() == 0u, "and dirties nothing");

    /* THE STATION HAS ITS OWN BIT, at the top, because it is not a subject. */
    const int ki = iotdata_node_settings_scalar_index("station");
    CHECK(ki >= 0, "the station is a named scalar");
    if (ki >= 0) {
        CHECK(iotdata_node_settings_key_write(&s, ki, "1234"), "writing it succeeds");
        CHECK((iotdata_node_settings_dirty_take() & IOTDATA_NODE_SETTINGS_DIRTY_STATION) != 0u, "and sets the station's own bit, which is not any subject's");
        CHECK(iotdata_node_settings_station(&s) == 1234u, "and the value took");
    }
}

/* ------------------------------------------------------------------------------------------- */

/* THE TEXT FORM IS THE SAME VOCABULARY the config file, the command line and the console all use,
 * so the property that matters is that it ROUND TRIPS: what a listing prints must be what a write
 * takes, or a schedule cannot be read off one node and pasted into another.
 */
static void test_text_round_trip(void) {
    printf("\na rule list formatted, parsed back, and formatted again comes out identical\n");
    fresh();

    static const char *const cases[] = {
        "at-startup", "on-period:5m", "on-change:1m", "at-startup, on-period:360m", "on-period:360m/5", "on-period:60m/8/3", "on-event",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        iotdata_node_settings_rule_t rules[RULES_MAX];
        uint8_t n = 0;
        memset(rules, 0, sizeof(rules));
        if (!iotdata_node_settings_rules_parse(cases[i], rules, &n)) {
            CHECK(false, "the text parses");
            continue;
        }
        /* STATUS takes any of these; RECEIVE would refuse a zero scope, which is its own rule. */
        CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, rules, n), "the parsed rules are accepted");
        char back[IOTDATA_NODE_SETTINGS_RULES_STR_MAX];
        CHECK(iotdata_node_settings_rules_fmt(&s, IOTDATA_NODE_TLV_STATUS, back, sizeof(back)), "and format back");
        CHECK(streq(back, cases[i]), "IDENTICALLY -- a listing can be pasted into a write");
    }

    /* `never` IS A VALUE AND READS AS ONE, as against an absent key, which says "leave this
       subject alone". */
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, NULL, 0u), "a subject set to report never");
    char never[IOTDATA_NODE_SETTINGS_RULES_STR_MAX];
    CHECK(iotdata_node_settings_rules_fmt(&s, IOTDATA_NODE_TLV_STATUS, never, sizeof(never)), "formats");
    CHECK(streq(never, "never"), "as the word `never`, which a write takes back");
    {
        iotdata_node_settings_rule_t rules[RULES_MAX];
        uint8_t n = 0xFFu;
        CHECK(iotdata_node_settings_rules_parse("never", rules, &n), "and `never` parses");
        CHECK(n == 0u, "to a list of no rules");
    }

    /* NONSENSE IS REFUSED, not half-parsed into something legal. */
    {
        iotdata_node_settings_rule_t rules[RULES_MAX];
        uint8_t n = 0;
        CHECK(!iotdata_node_settings_rules_parse("on-wednesday", rules, &n), "a trigger that does not exist is refused");
        CHECK(!iotdata_node_settings_rules_parse("on-period:5x", rules, &n), "and a unit that does not exist");
        CHECK(!iotdata_node_settings_rules_parse("on-period:99999m", rules, &n), "and a period past the cap");
        CHECK(!iotdata_node_settings_rules_parse("", rules, &n), "and nothing at all, which is not the same as `never`");
    }
}

/* ------------------------------------------------------------------------------------------- */

static void test_wire_form(void) {
    printf("\nthe wire form: a record per scheduled subject, and none for one scheduled never\n");
    fresh();

    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    iotdata_kvr_t kv;

    /* A SUBJECT WITH NO RULES IS NOT SENT. A read states what is scheduled, and a subject absent
       from a read has nothing scheduled -- the same conclusion a two-byte empty record gives, for
       two bytes less. The empty record exists for WRITES, where absence means "leave it alone". */
    const uint8_t before = _iotdata_node_settings_total(&s);
    CHECK(before > 0u, "the default schedule has some subjects in it");
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, NULL, 0u), "set STATUS to never");
    CHECK(_iotdata_node_settings_total(&s) == (uint8_t)(before - 1u), "and the count of SENT subjects drops by exactly one");

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    const int len = iotdata_node_settings_encode(&s, &kv, NULL, 0u);
    CHECK(len > 0, "the whole schedule encodes");

    /* EVERY RECORD THAT CAME OUT NAMES A SUBJECT THAT HAS RULES, and STATUS is not among them. */
    bool saw_status = false, saw_version = false;
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    unsigned records = 0;
    while (iotdata_kvr_next(buf, (size_t)len, &cur, &key, &val, &vlen)) {
        uint8_t subj = 0;
        char text[IOTDATA_NODE_SETTINGS_RULES_STR_MAX];
        if (iotdata_node_settings_record_fmt(val, vlen, &subj, text, sizeof(text))) {
            records++;
            if (subj == IOTDATA_NODE_TLV_STATUS)
                saw_status = true;
            if (subj == IOTDATA_NODE_TLV_VERSION)
                saw_version = true;
        }
    }
    CHECK(records > 0u, "and decodes into records");
    CHECK(!saw_status, "STATUS, set to never, is NOT on the wire");
    CHECK(saw_version, "while VERSION, which reports at startup, is");

    /* A SELECTION NARROWS IT. The selection is a list of SETTINGS keys, per TABLE 2a. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    const uint8_t only_version[1] = { IOTDATA_NODE_TLV_VERSION };
    const int one = iotdata_node_settings_encode(&s, &kv, only_version, 1u);
    CHECK(one > 0, "a narrowed read encodes");
    CHECK(one < len, "and is SHORTER than the whole schedule, which is what narrowing means");

    /* AND A WRITE OFF THE WIRE TAKES. */
    const iotdata_node_settings_rule_t r = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 7u };
    iotdata_node_settings_t other;
    iotdata_node_settings_defaults(&other, STATION);
    CHECK(iotdata_node_settings_rules_set(&other, IOTDATA_NODE_TLV_STATUS, &r, 1u), "a second block gets a distinct rule");
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    const int wlen = iotdata_node_settings_encode(&other, &kv, NULL, 0u);
    CHECK(wlen > 0, "which encodes");
    CHECK(iotdata_node_settings_apply(&s, buf, (size_t)wlen), "and applies onto the first");
    CHECK(iotdata_node_settings_period_s(&s, IOTDATA_NODE_TLV_STATUS) == 420u, "carrying the rule across: seven minutes, in seconds");
}

/* ------------------------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------------------------- */

/* PINNING, added 2026-12-03, and NOTHING HAD EVER TESTED IT -- eleven functions of this module had
 * no unit coverage at all and this family was all of them: pin, is_pinned, key_pin,
 * key_is_pinned, pin_report, report_is_pinned, plus freeze, touch and the saver seam.
 *
 * WHAT A PIN IS FOR: a value given on the COMMAND LINE outranks a stored one, and must also outrank
 * one that arrives OFF THE AIR. The pins are consulted in exactly two places inside apply() -- the
 * station scalar and the per-subject report rules -- and those two branches are the whole mechanism.
 * Which makes the untested case a nasty one: an unpinned build is indistinguishable from a working
 * pin until somebody else's settings frame lands and silently moves this node's station. There is
 * no error, no log and no failure; the node simply answers to a different address from then on.
 *
 * THE PINS ARE FILE-STATIC AND THERE IS NO UNPIN, which is deliberate (a pin is an argv fact, fixed
 * for the life of the process) and is also a hazard for a test suite: once a group pins something,
 * every later group in the same binary inherits it. So this group runs LAST of the behavioural ones
 * and the final checks assert the leak surface explicitly, rather than leaving the next author to
 * discover it through a failure somewhere unrelated. */
static void test_pinning(void) {
    printf("\na pinned value outranks a stored one AND one off the air, which is the only reason pins exist\n");
    fresh();

    uint8_t buf[128];
    iotdata_kvr_t kv;

    /* --- nothing is pinned to begin with, which is the precondition every assertion below needs - */
    CHECK(!iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION), "a fresh process pins no station");
    /* THE WINDOW IS PINNED BY ITS SUBJECT AND NOT BY A SCALAR BIT, which is what PIN_WINDOW's
       deletion says (finding 30): it is RECEIVE's own ON_PERIOD rule, so pin_report(RECEIVE) is
       the only thing that protects it, and asking about a scalar bit was asking the wrong axis. */
    CHECK(!iotdata_node_settings_report_is_pinned(IOTDATA_NODE_TLV_RECEIVE), "nor the window, which is RECEIVE's rule and pinned as one");
    CHECK(!iotdata_node_settings_report_is_pinned(IOTDATA_NODE_TLV_STATUS), "nor any subject's schedule");

    /* --- A STATION OFF THE AIR IS ADOPTED WHILE UNPINNED, which is the half that proves the next
           assertion is about the PIN and not about the frame being malformed ------------------- */
    {
        iotdata_node_settings_t other;
        iotdata_node_settings_defaults(&other, (uint16_t)(STATION + 1u));
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        const int wlen = iotdata_node_settings_encode(&other, &kv, NULL, 0u);
        CHECK(wlen > 0, "a neighbour's settings encode");
        CHECK(iotdata_node_settings_apply(&s, buf, (size_t)wlen), "and apply");
        CHECK(iotdata_node_settings_station(&s) == (uint16_t)(STATION + 1u), "an UNPINNED station is taken from the air -- so the air really can move it");
    }

    /* --- AND A PINNED ONE IS NOT. Same frame, same encoder, one bit different in this process. - */
    {
        iotdata_node_settings_defaults(&s, STATION);
        (void)iotdata_node_settings_dirty_take();
        iotdata_node_settings_pin(IOTDATA_NODE_SETTINGS_PIN_STATION);
        CHECK(iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION), "the station is pinned now");

        iotdata_node_settings_t other;
        iotdata_node_settings_defaults(&other, (uint16_t)(STATION + 7u));
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        const int wlen = iotdata_node_settings_encode(&other, &kv, NULL, 0u);
        /* APPLY() RETURNS "DID ANYTHING CHANGE", NOT "WAS THE FRAME GOOD" -- worth pinning, because
           the first draft of this group assumed the latter and read the refusal as a parse failure.
           A frame whose every value is pinned therefore returns FALSE, and that is correct: nothing
           moved. A caller that treats false as "malformed" would log a fault for a working pin. */
        CHECK(wlen > 0, "a frame carrying a DIFFERENT station encodes");
        CHECK(!iotdata_node_settings_apply(&s, buf, (size_t)wlen), "and apply() answers FALSE -- which means NOTHING CHANGED, not that the frame was bad");
        CHECK(iotdata_node_settings_station(&s) == STATION, "because the station does NOT move: the pin outranks the air, which is the whole mechanism");
        /* AND IT IS NOT REPORTED AS A CHANGE EITHER -- a refused write that marks the subject dirty
           would send a report announcing a value that did not change. Subject 31 is the station's. */
        CHECK((iotdata_node_settings_dirty_take() & ((uint32_t)1u << 31)) == 0, "and nothing is marked dirty, so no report goes out claiming a move that did not happen");
    }

    /* --- THE SAME TWO HALVES FOR A SUBJECT'S SCHEDULE, which is the other consulted branch ----- */
    {
        iotdata_node_settings_defaults(&s, STATION);
        (void)iotdata_node_settings_dirty_take();

        iotdata_node_settings_t other;
        iotdata_node_settings_defaults(&other, STATION);
        /* SEVEN MINUTES: the rule carries period_m and the accessor answers in seconds, which is
           the units discipline this project runs on -- the suffix is the unit. */
        const iotdata_node_settings_rule_t r = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 7u };
        CHECK(iotdata_node_settings_rules_set(&other, IOTDATA_NODE_TLV_STATUS, &r, 1u), "a neighbour carries a seven-minute STATUS rule");
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        const int wlen = iotdata_node_settings_encode(&other, &kv, NULL, 0u);
        CHECK(wlen > 0, "which encodes");

        /* unpinned: adopted */
        CHECK(iotdata_node_settings_apply(&s, buf, (size_t)wlen), "and applies");
        CHECK(iotdata_node_settings_period_s(&s, IOTDATA_NODE_TLV_STATUS) == 420u, "an UNPINNED schedule is taken from the air");

        /* pinned: refused, and the ORIGINAL rule is still there rather than cleared */
        iotdata_node_settings_defaults(&s, STATION);
        (void)iotdata_node_settings_dirty_take();
        const uint32_t before = iotdata_node_settings_period_s(&s, IOTDATA_NODE_TLV_STATUS);
        iotdata_node_settings_pin_report(IOTDATA_NODE_TLV_STATUS);
        CHECK(iotdata_node_settings_report_is_pinned(IOTDATA_NODE_TLV_STATUS), "STATUS's schedule is pinned now");
        CHECK(!iotdata_node_settings_apply(&s, buf, (size_t)wlen), "the same frame now reports nothing changed");
        CHECK(iotdata_node_settings_period_s(&s, IOTDATA_NODE_TLV_STATUS) == before, "because STATUS's schedule does NOT move");
        /* THE PIN IS PER SUBJECT, so a neighbour of the pinned one must still be reachable --
           otherwise one pin would freeze the whole schedule and nobody would notice until a rule
           they meant to change refused to. */
        CHECK(!iotdata_node_settings_report_is_pinned(IOTDATA_NODE_TLV_VERSION), "while VERSION's is untouched: the pin is PER SUBJECT, not a global freeze");
    }

    /* --- THE KEY-LEVEL VIEW of the same two masks, which is what the console and argv bridge use.
           It indexes scalars below SCALAR_COUNT and subjects above, so the boundary is the bug
           worth pinning: an off-by-one here reads a schedule pin as a station pin. ------------- */
    {
        CHECK(iotdata_node_settings_key_is_pinned(0), "key 0 is the station scalar, and it reads as pinned because this group pinned it");
        bool any_subject_pinned = false;
        for (int i = IOTDATA_NODE_SETTINGS_SCALAR_COUNT; i < IOTDATA_NODE_SETTINGS_KEY_COUNT; i++)
            if (iotdata_node_settings_key_is_pinned(i))
                any_subject_pinned = true;
        CHECK(any_subject_pinned, "and a key ABOVE the scalar count reads the per-subject mask, so the two halves of the index are wired to the two different masks");
        CHECK(!iotdata_node_settings_key_is_pinned(IOTDATA_NODE_SETTINGS_KEY_COUNT + 5), "while a key past the end is not pinned rather than reading off the end of either");
        CHECK(!iotdata_node_settings_key_is_pinned(-1), "and nor is a negative index");
    }

    /* --- AND THE KEY-LEVEL WRITE, WHICH IS THE ONE REAL CALLER AND HAD NO ASSERTION AT ALL.
           This group pins through pin() and pin_report() and reads back through key_is_pinned(), so
           the by-key-INDEX entry point -- iotdata_node_settings_key_pin(), the gateway's argv
           pinning at iotdata_gateway_conf.h:250 and nothing else -- was never called by anything
           (doc/node.md finding 29; §1.9 had claimed this family was covered whole, which is finding
           18's shape in an entry written to fix finding 18).
           WHAT CAN GO WRONG IS THE BOUNDARY, in the direction that is silent: an index mapped to
           the wrong mask pins SOMETHING, so an operator's `-D` still reports as protected while the
           value it names moves off the air. So each half is pinned by index and read back on the
           mask it belongs to, and on the other one too. ---------------------------------------- */
    {
        /* A SUBJECT NOBODY HAS PINNED YET, found rather than assumed: this file pins STATUS above
           and there is no unpin, so the first unpinned reportable subject is the only safe target
           and asserting the precondition is what makes the flip below mean anything. */
        int key = -1;
        uint8_t subject = 0;
        for (int i = IOTDATA_NODE_SETTINGS_SCALAR_COUNT; i < IOTDATA_NODE_SETTINGS_KEY_COUNT && key < 0; i++) {
            const uint8_t sub = _iotdata_node_settings_key_subject(i);
            if (iotdata_node_tlv_is_reportable(sub) && !iotdata_node_settings_report_is_pinned(sub)) {
                key = i;
                subject = sub;
            }
        }
        CHECK(key >= 0, "there is a reportable subject whose schedule nothing has pinned");
        CHECK(!iotdata_node_settings_key_is_pinned(key), "and its key reads as unpinned, which is this assertion's precondition");
        iotdata_node_settings_key_pin(key);
        CHECK(iotdata_node_settings_key_is_pinned(key), "pinning BY KEY INDEX pins it");
        CHECK(iotdata_node_settings_report_is_pinned(subject), "and it landed in the per-SUBJECT mask, which is where a schedule key is consulted");

        /* AND THE SCALAR HALF LANDS IN THE OTHER MASK. Key 0 is the station and is already pinned
           here, so what is asserted is that the write is idempotent and does not spill: a scalar
           index must not reach the report mask, or one `-D station=` would freeze a schedule. */
        const uint32_t reports_before = _iotdata_node_settings_pin_report;
        iotdata_node_settings_key_pin(0);
        CHECK(iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION), "pinning key 0 pins the station scalar");
        CHECK(_iotdata_node_settings_pin_report == reports_before, "and touches no subject's schedule: the two halves of the index are two masks and nothing crosses");

        /* OUT OF RANGE PINS NOTHING -- both ends, and neither may reach a mask. A negative index
           shifted into a mask is undefined behaviour, which is the reason this guard exists. */
        const uint8_t scalars_before = _iotdata_node_settings_pin;
        const uint32_t reports_after = _iotdata_node_settings_pin_report;
        iotdata_node_settings_key_pin(-1);
        iotdata_node_settings_key_pin(IOTDATA_NODE_SETTINGS_KEY_COUNT);
        iotdata_node_settings_key_pin(IOTDATA_NODE_SETTINGS_KEY_COUNT + 99);
        CHECK(_iotdata_node_settings_pin == scalars_before && _iotdata_node_settings_pin_report == reports_after, "an index outside the vocabulary pins nothing at all, at either end");
    }

    /* --- FREEZE: the restore-to image, which is the only way anything can say what a default WAS.
           Asserted through the one observable it has -- a defaulted block coming back to the frozen
           value rather than to the compile-time one. ------------------------------------------- */
    {
        iotdata_node_settings_t snap;
        iotdata_node_settings_defaults(&snap, (uint16_t)(STATION + 11u));
        iotdata_node_settings_freeze(&snap);
        /* READ DIRECTLY, because the snapshot has no accessor: it is the file-static the state layer
           is handed as a block's `defaults`, so this is the same memory a reset restores from. */
        CHECK(_iotdata_node_settings_default.station == (uint16_t)(STATION + 11u), "freeze() publishes the snapshot as THE default, which is what a reset restores to");
        iotdata_node_settings_defaults(&snap, STATION);
        iotdata_node_settings_freeze(&snap);
        CHECK(_iotdata_node_settings_default.station == STATION, "and freezing again replaces it, so the image tracks the build rather than the first caller");
    }

    /* --- THE LEAK SURFACE, SAID OUT LOUD. There is no unpin, so these two facts are true for the
           rest of this binary. Asserted rather than commented, because the next author to add a
           group that applies a station off the air will otherwise watch it refuse for no visible
           reason -- the pin was set in a group they never read. ---------------------------------- */
    CHECK(iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION), "THE STATION PIN IS STILL SET and cannot be cleared: any later group in this binary inherits it");
    CHECK(iotdata_node_settings_report_is_pinned(IOTDATA_NODE_TLV_STATUS), "and so is STATUS's schedule pin -- which is why this group runs last");
}

static void test_keys(void) {
    printf("\nthe key vocabulary: one namespace, one key per subject, every name round-tripping\n");
    fresh();

    /* EVERY KEY THE BRIDGE NAMES MUST BE FINDABLE BY THAT NAME. A key that formats one way and
       indexes another is a setting nobody can write from a file. */
    unsigned named = 0;
    for (int k = 0; k < IOTDATA_NODE_SETTINGS_KEY_COUNT; k++) {
        char key[IOTDATA_NODE_SETTINGS_KEY_MAX];
        if (!iotdata_node_settings_key_name(k, key, sizeof(key)))
            continue;
        named++;
        CHECK(iotdata_node_settings_key_index(key) == k, "a key's name indexes back to the key it came from");
        CHECK(iotdata_node_settings_key_is_ours(key), "and is recognised as this module's");
    }
    CHECK(named > 0u, "there are keys to check");

    /* THE NAMESPACE IS THE PREFIX, and a key without it belongs to somebody else. */
    CHECK(!iotdata_node_settings_key_is_ours("mqtt-host"), "another module's key is not ours");
    CHECK(!iotdata_node_settings_key_is_ours(""), "and neither is an empty one");
    CHECK(iotdata_node_settings_key_index("node-nosuchthing") < 0, "an unknown key in our own namespace still indexes to nothing");
    CHECK(iotdata_node_settings_key_index("station") < 0, "and a scalar's BARE name is not a key: a key carries the prefix");
    CHECK(iotdata_node_settings_scalar_index("station") >= 0, "while the scalar index does take the bare name");
    CHECK(iotdata_node_settings_scalar_index("nosuchscalar") < 0, "and refuses one it does not know");
    CHECK(iotdata_node_settings_scalar_name(-1) == NULL, "a scalar index below the range has no name");
    CHECK(iotdata_node_settings_scalar_name(IOTDATA_NODE_SETTINGS_SCALAR_COUNT) == NULL, "nor one past it");

    /* READ AND WRITE THROUGH THE SAME INDEX, which is what makes a config file and a console agree. */
    const int ki = iotdata_node_settings_scalar_index("station");
    if (ki >= 0) {
        char val[32];
        CHECK(iotdata_node_settings_key_write(&s, ki, "77"), "the station takes a written value");
        CHECK(iotdata_node_settings_key_read(&s, ki, val, sizeof(val)), "and reads back");
        CHECK(streq(val, "77"), "as the same text that was written");
        CHECK(!iotdata_node_settings_key_write(&s, ki, "notanumber"), "and refuses text that is not a number");
        CHECK(iotdata_node_settings_station(&s) == 77u, "leaving the value it had");
    }
}

/* ------------------------------------------------------------------------------------------- */

/* Build a SETTINGS buffer of N filter records (or one with no value, which is the clear). */
static uint8_t f_kv[128];
static size_t f_filter(const uint8_t *entries, const uint8_t len) {
    iotdata_kvr_t b;
    iotdata_kvr_init(&b, f_kv, sizeof(f_kv));
    iotdata_kvr_add(&b, IOTDATA_NODE_SETTINGS_FILTER, entries, len);
    return b.len;
}
#define F_ENTRY(ix, st, ac) (uint8_t)(ix), (uint8_t)((st) >> 8), (uint8_t)((st) & 0xFF), (uint8_t)(ac)

static void test_filter_policy(void) {
    printf("\nthe filter policy: data, not verbs, and every row has an address\n");
    fresh();

    CHECK(iotdata_node_settings_filter_count(&s) == 0u, "a fresh node filters nobody: the policy is empty, which is an answer");

    /* ONE ROW, ADDRESSED. This is what the retired FILTERS_UPDATE could not do: say which row. */
    const uint8_t one[] = { F_ENTRY(3, 0x537, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(one, sizeof(one))), "a filter row is written");
    CHECK(iotdata_node_settings_filter_count(&s) == 1u, "and there is one");
    const iotdata_node_settings_filter_t *r = iotdata_node_settings_filter_at(&s, 0);
    CHECK(r && r->index == 3u && r->station == 0x537u && r->action == IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK, "with the index, station and action it was given");
    CHECK((iotdata_node_settings_dirty_take() & IOTDATA_NODE_SETTINGS_DIRTY_FILTER) != 0u, "and the policy's OWN dirty bit moved");

    /* NOT A SUBJECT BIT. Key 0x03 would be subject 3's schedule, and touching that would reset
       CONTROL's report clock on every filter write -- which is why the policy has a bit of its own. */
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(one, sizeof(one))) == false, "an identical write moves nothing");
    const uint8_t two[] = { F_ENTRY(4, 0x538, IOTDATA_NODE_CONTROL_NODE_FILTERS_ALLOW) };
    (void)iotdata_node_settings_apply(&s, f_kv, f_filter(two, sizeof(two)));
    CHECK((iotdata_node_settings_dirty_take() & (1u << IOTDATA_NODE_SETTINGS_FILTER)) == 0u, "and a filter write does NOT touch subject 3's schedule bit");

    /* RE-POINT ONE ROW, which is the whole argument for the index: the same address, a different
       station, and nothing said about any other row. */
    const uint8_t moved[] = { F_ENTRY(3, 0x5BF, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(moved, sizeof(moved))), "a row is re-pointed");
    CHECK(iotdata_node_settings_filter_count(&s) == 2u, "without adding one");
    r = iotdata_node_settings_filter_at(&s, 0);
    CHECK(r && r->index == 3u && r->station == 0x5BFu, "and it names the new station");

    /* NONE CLEARS THE ROW AT THAT INDEX, and the word was already in the vocabulary. */
    const uint8_t gone[] = { F_ENTRY(3, 0, IOTDATA_NODE_CONTROL_NODE_FILTERS_NONE) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(gone, sizeof(gone))), "NONE removes the row it addresses");
    CHECK(iotdata_node_settings_filter_count(&s) == 1u, "leaving the other");
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(gone, sizeof(gone))) == false, "and removing it again moves nothing");
    r = iotdata_node_settings_filter_at(&s, 0);
    CHECK(r && r->index == 4u, "the survivor is the one that was not addressed");

    /* A GROUP IN ONE RECORD -- "individual or in group", so the only framing rule is the divisor. */
    const uint8_t group[] = { F_ENTRY(0, 0x100, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK), F_ENTRY(1, 0x101, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK), F_ENTRY(2, 0x102, IOTDATA_NODE_CONTROL_NODE_FILTERS_ALLOW) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(group, sizeof(group))), "three rows in one record");
    CHECK(iotdata_node_settings_filter_count(&s) == 4u, "all three landed beside the one that was there");

    /* AN EMPTY VALUE CLEARS THE OPERATOR'S HALF, which is what retiring FILTERS_CLEAR cost and
       bought: one shape instead of three, and it persists. */
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(NULL, 0)), "an empty filter value clears");
    CHECK(iotdata_node_settings_filter_count(&s) == 0u, "every operator row");
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(NULL, 0)) == false, "and clearing an empty policy moves nothing");

    /* THE DEVICE'S HALF IS NOT WRITABLE FROM HERE. Ignored, not refused -- the ignore-unknown rule
       applied to a half this side does not own -- so the rest of a mixed write still takes. */
    const uint8_t mixed[] = { F_ENTRY(0x80, 0x200, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK), F_ENTRY(0x7F, 0x201, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(mixed, sizeof(mixed))), "a mixed write is applied");
    CHECK(iotdata_node_settings_filter_count(&s) == 1u, "and only the operator's row took");
    r = iotdata_node_settings_filter_at(&s, 0);
    CHECK(r && r->index == 0x7Fu, "0x7F is the last row an operator owns; 0x80 is the device's and was ignored");

    /* MALFORMED IS REFUSED RATHER THAN PART-APPLIED: a length that does not divide by the entry
       size is not a list of entries, and guessing where one ends is how a wrong row gets written. */
    const uint8_t ragged[] = { 1, 2, 3 };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(ragged, sizeof(ragged))) == false, "a ragged value changes nothing");
    CHECK(iotdata_node_settings_filter_count(&s) == 1u, "and leaves the policy as it was");

    /* AN ACTION OUTSIDE THE VOCABULARY, and a station outside the space, are both refused -- but
       BROADCAST is a legitimate thing to filter and must not be. */
    const uint8_t badact[] = { F_ENTRY(5, 0x300, 0x09) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(badact, sizeof(badact))) == false, "an action that is not block, allow or none is refused");
    const uint8_t bcast[] = { F_ENTRY(5, IOTDATA_STATION_BROADCAST, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(bcast, sizeof(bcast))), "blocking BROADCAST is allowed: that entry is how you refuse every broadcast");
    const uint8_t zero[] = { F_ENTRY(6, 0, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(zero, sizeof(zero))) == false, "station 0 is nobody and is refused");

    /* FULL IS REFUSED, NOT WRAPPED. */
    fresh();
    for (unsigned i = 0; i < IOTDATA_NODE_SETTINGS_FILTER_MAX; i++) {
        const uint8_t e[] = { F_ENTRY(i, 0x400 + i, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK) };
        CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(e, sizeof(e))), "the policy fills to its maximum");
    }
    const uint8_t over[] = { F_ENTRY(0x70, 0x4FF, IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(over, sizeof(over))) == false, "and one more is refused");
    CHECK(iotdata_node_settings_filter_count(&s) == (uint8_t)IOTDATA_NODE_SETTINGS_FILTER_MAX, "leaving it exactly full");
    /* A ROW IT ALREADY HOLDS IS NOT A NEW ROW, so a full table can still be edited. */
    const uint8_t edit[] = { F_ENTRY(0, 0x4AA, IOTDATA_NODE_CONTROL_NODE_FILTERS_ALLOW) };
    CHECK(iotdata_node_settings_apply(&s, f_kv, f_filter(edit, sizeof(edit))), "and a row it HAS can still be changed when full");

    /* IT READS BACK ON THE WIRE, which is what makes the setting an answer and not just a store. */
    uint8_t out[256];
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, out, sizeof(out));
    const uint8_t sel = IOTDATA_NODE_SETTINGS_FILTER;
    CHECK(iotdata_node_settings_encode(&s, &kv, &sel, 1) > 0, "a FILTER-only request is answered");
    size_t cur = 0, rows = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    bool all_filter = true, all_operator = true;
    while (iotdata_kvr_next(out, kv.len, &cur, &key, &val, &vlen)) {
        if (key != IOTDATA_NODE_SETTINGS_FILTER)
            all_filter = false;
        else {
            rows++;
            if (vlen != IOTDATA_NODE_SETTINGS_FILTER_ENTRY_SIZE || val[0] >= IOTDATA_NODE_SETTINGS_FILTER_INDEX_PROPRIETARY)
                all_operator = false;
        }
    }
    CHECK(all_filter, "a FILTER selection answers with filter records and nothing else -- not the station, not a schedule");
    CHECK(rows == (size_t)IOTDATA_NODE_SETTINGS_FILTER_MAX, "one record per row");
    CHECK(all_operator, "and every one is an operator row: the device's half is never reported as policy");
}

static void test_persistence(void) {
    printf("\nsettings live in the state block, and a node with no store says so\n");
    fresh();

    datastore_t ds;
    assert(datastore_open(&ds, "/tmp/iotdata-node-settings-test"));
    static iotdata_node_state_t st;
    iotdata_node_state_init(&st, &ds, "state");

    CHECK(!iotdata_node_settings_persists(NULL), "no state block, no persistence -- and that is an answer, not a fault");
    CHECK(iotdata_node_settings_attach(&s, &st), "settings attach to a state block");
    CHECK(iotdata_node_settings_persists(&st), "which does persist");

    const iotdata_node_settings_rule_t r = { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = 11u };
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, &r, 1u), "a rule is written");
    CHECK(iotdata_node_settings_commit(&s, &st), "and commits");

    /* A SECOND BLOCK ON THE SAME NODE, with its own tag and its own defaults to go back to. */
    static iotdata_node_settings_t second, second_defaults;
    iotdata_node_settings_defaults(&second, 0x111u);
    iotdata_node_settings_defaults(&second_defaults, 0x111u);
    CHECK(iotdata_node_settings_attach_as(&second, &st, 0x5345434Eu, &second_defaults), "a second block attaches under its own tag");
    CHECK(iotdata_node_settings_station(&second) == 0x111u, "and keeps its own station, not the first block's");
    CHECK(iotdata_node_settings_station(&s) == STATION, "while the first keeps its own");

    /* ATTACHING WITH NO STORE is a supported mode -- persistence off -- rather than a failure to
       report. The settings still work; they just do not survive a restart. */
    static iotdata_node_settings_t loose;
    iotdata_node_settings_defaults(&loose, 0x222u);
    (void)iotdata_node_settings_attach(&loose, NULL);
    CHECK(iotdata_node_settings_rules_set(&loose, IOTDATA_NODE_TLV_STATUS, &r, 1u), "a block with no store still takes a write");
    CHECK(iotdata_node_settings_period_s(&loose, IOTDATA_NODE_TLV_STATUS) == 660u, "and the value applies");
    CHECK(!iotdata_node_settings_commit(&loose, NULL), "it just cannot be committed anywhere");

    datastore_close(&ds);
}

/* ------------------------------------------------------------------------------------------- */

/* THE STATION ACROSS A VERSION BUMP, which is the one thing in this block that a firmware upgrade
   may not cost. Everything else here is re-derivable in seconds over the air; the station is this
   node's ADDRESS, so losing it means the channel an operator would use to restore it is the thing
   that broke. That is a visit, and this test is what stops the next layout change from booking one.
   The mechanism it exercises is iotdata_node_state's upgrade function (tested on its own terms in
   test_node_state.c); here it is driven through the REAL attach path, with the real tag, the real
   version and the real struct, because that is the arrangement that ships. */
static void test_station_survives_a_version_bump(void) {
    printf("\na version bump of the settings block costs the schedule, never the station\n");

    /* An older build's block: a different size, a different everything -- EXCEPT that the station is
       the first two bytes, which is the whole of what this mechanism assumes and what the static
       assertion at the top of iotdata_node_settings.h is there to keep true. The filler is 0xAA so
       that an upgrade which wrongly took the whole block cannot pass by looking like zeroes. */
    typedef struct {
        uint16_t station;
        uint8_t whatever[48];
    } settings_older_t;
    const uint16_t OLDER = (uint16_t)(IOTDATA_NODE_SETTINGS_STATE_VERSION - 1u);

    datastore_t ds;
    assert(datastore_open(&ds, "/tmp/iotdata-node-settings-test"));

    /* A node commissioned as 0x537 by a build whose settings block was a different shape. */
    (void)datastore_erase(&ds, "state");
    settings_older_t older;
    memset(&older, 0xAA, sizeof(older));
    older.station = STATION;
    static iotdata_node_state_t was;
    iotdata_node_state_init(&was, &ds, "state");
    CHECK(iotdata_node_state_insert(&was, IOTDATA_NODE_SETTINGS_STATE_TAG, OLDER, &older, sizeof(older), NULL), "an older settings block, under the same tag");
    (void)iotdata_node_state_load(&was);
    older.station = STATION;
    memset(older.whatever, 0xAA, sizeof(older.whatever));
    CHECK(iotdata_node_state_flush(&was), "written by the build that commissioned it");

    /* ...and now this build, whose block has moved. */
    static iotdata_node_settings_t upgraded;
    iotdata_node_settings_defaults(&upgraded, 0x001u); /* a station nobody assigned: the default */
    static iotdata_node_state_t now;
    iotdata_node_state_init(&now, &ds, "state");
    CHECK(iotdata_node_settings_attach(&upgraded, &now), "the new block attaches");
    CHECK(iotdata_node_state_load(&now), "and the load reports that something came back");
    CHECK(iotdata_node_settings_station(&upgraded) == STATION, "THE STATION SURVIVED -- the node still answers to the identity it was commissioned with");
    CHECK(now.stat_upgraded == 1u && now.stat_restored == 0u, "as an upgrade and not as a restore: the bytes were not reinterpreted, one field was carried");
    CHECK(now.dirty, "and the image is due a rewrite in this build's shape");
    /* AND NOTHING ELSE CAME ACROSS, which is the half that a passing station would hide: the filler
       was 0xAA, so a schedule or a filter row carrying any of it would be plainly visible here. */
    CHECK(iotdata_node_settings_filter_count(&upgraded) == 0u, "the filter policy defaulted rather than being read out of a layout that no longer exists");
    CHECK(iotdata_node_settings_rule_count(&upgraded, IOTDATA_NODE_TLV_STATUS) == iotdata_node_settings_rule_count(&_iotdata_node_settings_default, IOTDATA_NODE_TLV_STATUS),
          "and so did the reporting schedule -- re-derivable, so not worth guessing at");

    /* A STATION THAT COULD NEVER HAVE BEEN ASSIGNED IS NOT TAKEN. These are bytes off a flash part
       read through an assumption about a build that is gone; a node wearing somebody else's name is
       worse off than a node that needs re-commissioning, because it would answer to it. */
    const uint16_t implausible[] = { 0u, (uint16_t)(IOTDATA_STATION_ASSIGNABLE_MAX + 1u) };
    for (size_t i = 0; i < sizeof(implausible) / sizeof(implausible[0]); i++) {
        (void)datastore_erase(&ds, "state");
        memset(&older, 0xAA, sizeof(older));
        older.station = implausible[i];
        static iotdata_node_state_t bad;
        iotdata_node_state_init(&bad, &ds, "state");
        (void)iotdata_node_state_insert(&bad, IOTDATA_NODE_SETTINGS_STATE_TAG, OLDER, &older, sizeof(older), NULL);
        (void)iotdata_node_state_load(&bad);
        older.station = implausible[i];
        CHECK(iotdata_node_state_flush(&bad), "an older block holding a station no installer could have set");

        static iotdata_node_settings_t refused;
        iotdata_node_settings_defaults(&refused, 0x001u);
        static iotdata_node_state_t after;
        iotdata_node_state_init(&after, &ds, "state");
        (void)iotdata_node_settings_attach(&refused, &after);
        (void)iotdata_node_state_load(&after);
        CHECK(iotdata_node_settings_station(&refused) == 0x001u, "it is not taken: the default stands and the node says it needs commissioning");
        CHECK(after.stat_upgraded == 0u && after.stat_defaulted == 1u, "and it is counted as a defaulted block, not as a successful upgrade");
    }

    datastore_close(&ds);
}

/* ------------------------------------------------------------------------------------------- */

static void test_boundaries(void) {
    printf("\nthe limits of the little string helpers everything above is built out of\n");

    /* THESE FOUR ARE THE OLDEST CODE IN THE FILE and every formatter and parser goes through them,
       so their edges are everyone's edges. */
    char out[16];
    size_t n;

    /* _cat FILLS TO THE BRIM AND REFUSES PAST IT, leaving a terminated string either way. */
    n = 0;
    out[0] = '\0';
    CHECK(_iotdata_node_settings_cat(out, sizeof(out), &n, "123456789012345"), "fifteen characters fit a sixteen-byte buffer");
    CHECK(n == 15u && streq(out, "123456789012345"), "exactly, with the terminator in the last byte");
    CHECK(!_iotdata_node_settings_cat(out, sizeof(out), &n, "x"), "ONE MORE is refused");
    CHECK(n == 15u, "and the cursor did not move");
    n = 0;
    out[0] = '\0';
    CHECK(!_iotdata_node_settings_cat(out, 1u, &n, "x"), "a one-byte buffer holds only a terminator, so nothing fits");
    CHECK(!_iotdata_node_settings_cat(out, 0u, &n, "x"), "and a zero-byte buffer refuses too");
    n = 0;
    CHECK(_iotdata_node_settings_cat(out, sizeof(out), &n, ""), "an empty string IS appendable: nothing to add is not a failure");
    CHECK(n == 0u, "and adds nothing");

    /* _u2a, at both ends of the range it has to print. */
    char num[12];
    CHECK(_iotdata_node_settings_u2a(0u, num, sizeof(num)) && streq(num, "0"), "zero prints as one digit");
    CHECK(_iotdata_node_settings_u2a(0xFFFFFFFFu, num, sizeof(num)) && streq(num, "4294967295"), "and the widest u32 as ten, which is why the buffer is twelve");
    CHECK(!_iotdata_node_settings_u2a(100u, num, 3u), "a buffer one byte short of the digits plus terminator is refused");
    CHECK(_iotdata_node_settings_u2a(100u, num, 4u), "and one exactly long enough is not");

    /* _a2u: decimal and hex, and nothing else. */
    uint32_t v = 0xDEADu;
    CHECK(_iotdata_node_settings_a2u("0", &v) && v == 0u, "zero parses");
    CHECK(_iotdata_node_settings_a2u("4294967295", &v) && v == 0xFFFFFFFFu, "and the widest u32");
    CHECK(_iotdata_node_settings_a2u("0xFF", &v) && v == 255u, "hex parses with the 0x prefix");
    CHECK(_iotdata_node_settings_a2u("0xff", &v) && v == 255u, "in either case");
    CHECK(!_iotdata_node_settings_a2u("", &v), "an empty string is not a number");
    CHECK(!_iotdata_node_settings_a2u("0x", &v), "nor a bare prefix with no digits");
    CHECK(!_iotdata_node_settings_a2u("12a", &v), "nor a decimal with a letter in it");
    CHECK(!_iotdata_node_settings_a2u("0xg", &v), "nor a hex digit that is not one");

    /* _a2b takes the four spellings each way and refuses the rest. */
    bool b = false;
    CHECK(_iotdata_node_settings_a2b("on", &b) && b, "`on` is true");
    CHECK(_iotdata_node_settings_a2b("1", &b) && b, "and so is `1`");
    CHECK(_iotdata_node_settings_a2b("off", &b) && !b, "`off` is false");
    CHECK(_iotdata_node_settings_a2b("0", &b) && !b, "and so is `0`");
    CHECK(!_iotdata_node_settings_a2b("maybe", &b), "and anything else is refused rather than guessed at");
    CHECK(!_iotdata_node_settings_a2b("", &b), "including nothing at all");

    /* THE FORMATTER'S BOUND. A list of RULES_MAX maximal rules must fit the string the header sizes
       for it -- the comment claims 30 characters per rule plus ", ", and if that ever stopped being
       true a listing would silently come out truncated. */
    fresh();
    iotdata_node_settings_rule_t wide[RULES_MAX];
    for (uint8_t i = 0; i < RULES_MAX; i++)
        wide[i] = (iotdata_node_settings_rule_t){ .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD, .period_m = (uint16_t)IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX, .scope = 0xFFFFu, .specific = 0xFFFFu };
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_STATUS, wide, RULES_MAX), "a full list of maximal rules is accepted");
    char big[IOTDATA_NODE_SETTINGS_RULES_STR_MAX];
    CHECK(iotdata_node_settings_rules_fmt(&s, IOTDATA_NODE_TLV_STATUS, big, sizeof(big)), "AND FITS the string the header sizes for it");
    CHECK(strlen(big) < sizeof(big), "with the terminator inside the buffer");
    /* and one byte short of that is refused rather than truncated */
    CHECK(!iotdata_node_settings_rules_fmt(&s, IOTDATA_NODE_TLV_STATUS, big, strlen(big)), "a buffer one byte too small is refused, not filled with a shorter schedule");

    /* AND IT PARSES BACK, which is the only proof the bound is the right one. */
    {
        iotdata_node_settings_rule_t back[RULES_MAX];
        uint8_t cnt = 0;
        CHECK(iotdata_node_settings_rules_parse(big, back, &cnt), "the widest listing parses back");
        CHECK(cnt == RULES_MAX, "to the same number of rules");
        CHECK(back[0].period_m == (uint16_t)IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX && back[0].scope == 0xFFFFu && back[0].specific == 0xFFFFu, "with every field intact");
    }
}

/* ------------------------------------------------------------------------------------------- */

/* NULL: every pointer, on every function that takes one, other than the context pointer, which is always asserted
 */
static void test_null(void) {
    printf("\nevery pointer may be NULL, and the string helpers were where it mattered\n");
    fresh();

    /* THE STATE AND THE BLOCK. Several of these are supported modes rather than faults, and the
       group says which is which. */
    CHECK(!iotdata_node_settings_report_set(&s, NULL), "a write with no record to write is refused");
    CHECK(!_iotdata_node_settings_report_same(&s, NULL), "and no record is not the same as what is there");

    CHECK(!_iotdata_node_settings_rule_is_valid(IOTDATA_NODE_TLV_VERSION, NULL), "no rule is not a valid rule");
    /* A COUNT WITH NO RULES. The explicit guard REMOVES UNDEFINED BEHAVIOUR rather than changing
       an answer: `&rules[0]` on a NULL pointer is undefined in C even though every compiler here
       evaluates it to NULL, which _rule_is_valid then refuses. So taking the guard out does not
       fail this assertion -- checked, not assumed -- and the guard stays because the standard, not
       the test, is the thing being satisfied. */
    CHECK(!iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_VERSION, NULL, 1u), "a count with no rules is refused");
    CHECK(iotdata_node_settings_rules_set(&s, IOTDATA_NODE_TLV_VERSION, NULL, 0u), "while NO rules and a count of zero is the documented way to say `never`");

    CHECK(!iotdata_node_settings_apply(&s, NULL, 8u), "and a length with no bytes -- which is what a driver with nothing to hand over looks like");

    {
        uint8_t buf[64];
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        CHECK(iotdata_node_settings_encode(&s, NULL, NULL, 0u) < 0, "and with nothing to encode");
    }

    /* THE STRING HELPERS -- the fourteen that faulted. */
    {
        char out[16];
        size_t n = 0;
        uint32_t v = 0;
        bool b = false;
        CHECK(!_iotdata_node_settings_cat(NULL, 8u, &n, "x"), "cat with no destination is refused");
        CHECK(!_iotdata_node_settings_cat(out, sizeof(out), NULL, "x"), "cat with no cursor is refused -- it is an in/out parameter, not a hint");
        CHECK(!_iotdata_node_settings_cat(out, sizeof(out), &n, NULL), "cat with nothing to add is refused");
        CHECK(!_iotdata_node_settings_u2a(5u, NULL, 8u), "u2a with no destination is refused");
        CHECK(!_iotdata_node_settings_a2u(NULL, &v), "a2u with no text is refused");
        CHECK(!_iotdata_node_settings_a2u("5", NULL), "and with nowhere to put the number");
        CHECK(v == 0u, "which it did not write to anyway");
        CHECK(!_iotdata_node_settings_a2b(NULL, &b), "a2b with no text is refused");
        CHECK(!_iotdata_node_settings_a2b("true", NULL), "and with nowhere to put the answer");
        CHECK(!_iotdata_node_settings_same(NULL, "x", false), "two names where one is absent do not match");
        CHECK(!_iotdata_node_settings_same("x", NULL, false), "in either position");
        CHECK(!_iotdata_node_settings_same(NULL, NULL, false), "and two absent names are not a match either -- absent is not a value");
    }

    /* THE FORMATTERS AND PARSERS. */
    {
        char out[64];
        size_t n = 0;
        uint8_t subj = 0, cnt = 0;
        iotdata_node_settings_rule_t rules[RULES_MAX];
        const iotdata_node_settings_rule_t r = { .trigger = IOTDATA_NODE_TRIGGER_AT_STARTUP };
        n = 0;
        CHECK(!_iotdata_node_settings_rule_fmt(&r, NULL, 8u, &n), "and with no destination");
        CHECK(!_iotdata_node_settings_rule_fmt(&r, out, sizeof(out), NULL), "and with no cursor");
        CHECK(!iotdata_node_settings_rules_fmt(&s, IOTDATA_NODE_TLV_VERSION, NULL, 8u), "and with no destination");
        CHECK(!iotdata_node_settings_rules_fmt(&s, IOTDATA_NODE_TLV_VERSION, out, 0u), "and with no room");
        CHECK(!iotdata_node_settings_record_fmt(NULL, 4u, &subj, out, sizeof(out)), "record_fmt with no record is refused");
        CHECK(!iotdata_node_settings_record_fmt((const uint8_t *)"\x01\x02\x03\x04", 4u, NULL, out, sizeof(out)), "and with nowhere to report the subject");
        CHECK(!iotdata_node_settings_record_fmt((const uint8_t *)"\x01\x02\x03\x04", 4u, &subj, NULL, 8u), "and with no destination");
        CHECK(!iotdata_node_settings_rules_parse(NULL, rules, &cnt), "rules_parse with no text is refused");
        CHECK(!iotdata_node_settings_rules_parse("at-startup", NULL, &cnt), "and with nowhere to put the rules");
        CHECK(!iotdata_node_settings_rules_parse("at-startup", rules, NULL), "and with nowhere to put the count");
        CHECK(!iotdata_node_settings_key_name(0, NULL, 8u), "key_name with no destination is refused");
        CHECK(iotdata_node_settings_key_index(NULL) < 0, "key_index of no name is nothing");
        CHECK(iotdata_node_settings_scalar_index(NULL) < 0, "and so is scalar_index");
        CHECK(!iotdata_node_settings_key_is_ours(NULL), "no key is not our key");
        CHECK(!iotdata_node_settings_key_read(&s, 0, NULL, 8u), "and with no destination");
        CHECK(!iotdata_node_settings_key_write(&s, 0, NULL), "and with no text to write");
    }
}

/* ------------------------------------------------------------------------------------------- */

int main(void) {
    printf("test_node_settings\n");
    test_validity();
    test_seeding();
    test_rules_set();
    test_dirty_mask();
    test_text_round_trip();
    test_wire_form();
    test_keys();
    test_filter_policy();
    test_persistence();
    test_station_survives_a_version_bump();
    test_boundaries();
    /* LAST OF THE BEHAVIOURAL GROUPS, and deliberately: pinning is file-static with no unpin, so a
       group that pins leaves it pinned for every group after it in this binary. The group's own
       final checks assert that leak rather than hiding it. */
    test_pinning();
    test_null();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
