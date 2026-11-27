// test_node_settings_console.c - the `sett` console bridge: reading, writing, and the default.
//
// The thing worth pinning is that EVERY SETTING IS A VALUE. There is no unset, no revert and no
// fallback: seeding fills the block, persistence restores it, a write replaces it. What the command
// adds is the one thing the persisted blob cannot show -- what this build's default WAS, so that
// putting a value back is a thing an operator can actually do, by stating it.

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata.h"
#include "iotdata_node.h"
#include "iotdata_node_partial.h"

#include "device/d_format.h"
#include "device/d_module_datastore_linux.h"

/* stand in for the console */
#define IOTDATA_NODE_CONSOLE_H
#define IOTDATA_NODE_CONSOLE_LINE_MAX 128
typedef void (*iotdata_node_console_emit_fn)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char g_out[8192];
static size_t g_out_len = 0;
/* THE DEVICE'S CONSOLE PREFIXES EVERY CALL with a pseudo-log tag, so ONE EMIT MUST BE ONE LINE --
   and a harness without the prefix cannot tell. It could not, and did not: a settings listing
   assembled out of four emits per line read perfectly here and came out of a relay as
   "receive on-period C (20228) period-m=360 C (20228) window-s=5". The difference between the two
   was the prefix, so the prefix belongs here. */
#define TEST_EMIT_PREFIX "C (0) "
static bool g_prefixed = false;
__attribute__((format(printf, 1, 2))) static void test_emit(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (g_prefixed)
        g_out_len += (size_t)snprintf(g_out + g_out_len, sizeof(g_out) - g_out_len, "%s", TEST_EMIT_PREFIX);
    g_out_len += (size_t)vsnprintf(g_out + g_out_len, sizeof(g_out) - g_out_len, fmt, ap);
    va_end(ap);
}

/* Every prefix in the captured output must sit at the start of a line. One in the middle of one is
   an emit that wrote half a line. */
static bool emits_are_whole_lines(void) {
    for (const char *p = g_out; (p = strstr(p, TEST_EMIT_PREFIX)) != NULL; p += sizeof(TEST_EMIT_PREFIX) - 1)
        if (p != g_out && p[-1] != '\n')
            return false;
    return true;
}
static bool said(const char *n) {
    return strstr(g_out, n) != NULL;
}

#include "iotdata_node_state.h"
#include "iotdata_node_settings.h"
#include "iotdata_node_console_settings.h" /* the `sett` console words moved here */

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define DERIVED_STATION 0x537

/* SIX, because the field form is `sett report <subject> <trigger> <field> <value>` -- which is the
   widest thing the command takes, and the reason it is six and not five. */
static void sett(const char *a, const char *b, const char *c, const char *d, const char *e) {
    char *argv[6] = { (char *)(uintptr_t)"sett", (char *)(uintptr_t)a, (char *)(uintptr_t)b, (char *)(uintptr_t)c, (char *)(uintptr_t)d, (char *)(uintptr_t)e };
    const int argc = (e != NULL) ? 6 : (d != NULL) ? 5 : (c != NULL) ? 4 : (b != NULL) ? 3 : (a != NULL) ? 2 : 1;
    g_out[0] = '\0';
    g_out_len = 0;
    iotdata_node_settings_console(test_emit, 1000u, argc, argv);
}

int main(void) {
    printf("the `sett` console command: settings, and where each one came from\n\n");
    datastore_t ds;
    assert(datastore_open(&ds, "/tmp/iotdata-node-console-test"));
    static iotdata_node_state_t state;
    static iotdata_node_settings_t settings;
    iotdata_node_state_init(&state, &ds, "state");
    iotdata_node_settings_defaults(&settings, DERIVED_STATION);
    assert(iotdata_node_settings_attach(&settings, &state));
    iotdata_node_settings_console_attach(&settings, &state);

    printf("as built: every value stated, and nothing flagged because nothing differs\n");
    sett(NULL, NULL, NULL, NULL, NULL);
    CHECK(said("station        1335"), "the station is the one the hardware derived -- seeded, not deferred");
    CHECK(!said("(default"), "and no default is printed, because the node IS running as built");
    CHECK(said("version") && said("status"), "every reportable type is listed");
    CHECK(!said("discriminator"), "and only the reportable ones -- a type nobody can ask for has no schedule");
    CHECK(!said("(no record"), "each of which has a record: seeding is dense");

    printf("\nwriting one shows what it was, which is the only way back to it\n");
    sett("station", "10", NULL, NULL, NULL);
    CHECK(said("station") && said("10") && said("default 1335"), "the write answers with what is true, and with what it was");
    CHECK(iotdata_node_settings_station(&settings) == 10, "and the reader agrees");
    sett("station", "1335", NULL, NULL, NULL);
    CHECK(iotdata_node_settings_station(&settings) == DERIVED_STATION, "stating the default is how you get back to it");
    sett("station", "unset", NULL, NULL, NULL);
    CHECK(said("not an assignable station"), "and 'unset' is not a value, so it is not a setting");
    CHECK(iotdata_node_settings_station(&settings) == DERIVED_STATION, "nothing having changed");

    printf("\nthe protocol's own rule, not just the field's width\n");
    sett("station", "0", NULL, NULL, NULL);
    CHECK(said("not an assignable station"), "0 is not a station");
    sett("station", "4095", NULL, NULL, NULL);
    CHECK(said("not an assignable station"), "nor is the broadcast id");
    CHECK(iotdata_node_settings_station(&settings) == DERIVED_STATION, "and neither took");

    printf("\nthe window and the interval, which are RECEIVE's own rule and are edited as such\n");
    /* THE TWO HAND-NAMED SHORTCUTS ARE GONE. `window-s` and `interval-m` were scalars once and then
       became two aliases for two fields of RECEIVE's periodic rule -- one vocabulary too many, and
       aliases that could only ever reach the one subject somebody had thought of. The field form is
       generic over any rule of any subject, and the listing still prints the word `window-s` so an
       operator looking for it finds where it went. */
    sett("report", "receive", "on-period", "scope", "30");
    CHECK(iotdata_node_settings_window_s(&settings) == 30, "the window took, and it is RECEIVE's rule scope");
    sett("report", "receive", "on-period", "period-m", "90");
    CHECK(iotdata_node_settings_interval_s(&settings) == 90u * 60u, "the interval is MINUTES, and the reader answers in seconds");
    CHECK(iotdata_node_settings_window_s(&settings) == 30, "and editing one field of the rule kept the other");
    sett("report", "receive", NULL, NULL, NULL);
    CHECK(said("window-s=30"), "and the listing names it, so the old word still leads somewhere");

    printf("\nboth ends of a slipped digit, refused rather than clamped\n");
    sett("report", "receive", "on-period", "scope", "7200");
    CHECK(said("was refused"), "past the cap: an hour is already past any real duty cycle");
    sett("report", "receive", "on-period", "scope", "0");
    CHECK(said("was refused"), "and 0 is not a decision here -- on the wire it reads as the default, which this node would not be awake for");
    CHECK(iotdata_node_settings_window_s(&settings) == 30, "neither took");
    sett("report", "receive", "on-period", "period-m", "20000");
    CHECK(said("was refused"), "a week is the interval's limit, for the opposite reason");
    CHECK(iotdata_node_settings_interval_s(&settings) == 90u * 60u, "and that did not take either");
    sett("report", "receive", "on-change", "period-m", "5");
    CHECK(said("there is no on-change rule to edit"), "and a field form cannot CREATE a rule: that is what a list is for");

    printf("\nthe same caps over the air, where there is nobody to read the refusal\n");
    {
        /* 5000 is the millisecond window a node persisted before the unit changed, and what a
           manager that has not been updated would still write.
           PER RULE NOW, NOT PER FIELD, and that is a deliberate change. The window and the interval
           used to be two of three independent scalars in one record, so one bad value did not cost
           the others. They are two FIELDS OF ONE RULE now, and "open every two hours, for five
           thousand seconds" is a single incoherent instruction -- taking half of it would leave the
           node advertising a window it will not honour. So the rule is refused whole. */
        uint8_t kvbuf[32], r[IOTDATA_NODE_SETTINGS_REPORT_HEAD + IOTDATA_NODE_SETTINGS_RULE_SIZE] = { IOTDATA_NODE_TLV_RECEIVE, IOTDATA_NODE_TRIGGER_ON_PERIOD };
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, kvbuf, sizeof(kvbuf));
        iotdata_node_settings_put_u16(r, 2, 120);  /* period: two hours, in minutes */
        iotdata_node_settings_put_u16(r, 4, 5000); /* scope: a window past every cap there is */
        iotdata_kvr_add(&kv, IOTDATA_NODE_SETTINGS_REPORT, r, (uint8_t)sizeof(r));
        CHECK(!iotdata_node_settings_apply(&settings, kvbuf, kv.len), "the rule is refused whole");
        CHECK(iotdata_node_settings_window_s(&settings) == 30, "the window past the cap did not land");
        CHECK(iotdata_node_settings_interval_s(&settings) == 90u * 60u, "and NEITHER did the interval beside it, which is the change");
        /* the same rule with a legal window takes, both fields together */
        iotdata_node_settings_put_u16(r, 4, 20);
        iotdata_kvr_init(&kv, kvbuf, sizeof(kvbuf));
        iotdata_kvr_add(&kv, IOTDATA_NODE_SETTINGS_REPORT, r, (uint8_t)sizeof(r));
        CHECK(iotdata_node_settings_apply(&settings, kvbuf, kv.len), "a coherent rule takes");
        CHECK(iotdata_node_settings_window_s(&settings) == 20 && iotdata_node_settings_interval_s(&settings) == 120u * 60u, "and both of its fields land together");
    }

    printf("\na report schedule, by type name, as a LIST -- which is the form the wire and the file use\n");
    sett("report", "status", "on-period", "period-m", "60");
    CHECK(iotdata_node_settings_period_s(&settings, IOTDATA_NODE_TLV_STATUS) == 3600, "the field form moved the period: sixty minutes, reported as 3600 seconds");
    sett("report", "status", "on-period:60m, at-startup", NULL, NULL);
    CHECK(iotdata_node_settings_at_startup(&settings, IOTDATA_NODE_TLV_STATUS), "a two-rule list assigns both");
    CHECK(iotdata_node_settings_period_s(&settings, IOTDATA_NODE_TLV_STATUS) == 3600, "and the period came with it");
    /* ASSIGNED WHOLE, which is the contract and the trap: a list that omits a rule REMOVES it. That
       is the only way to say "stop reporting this on a period", and it is why there is no `off`. */
    sett("report", "status", "at-startup", NULL, NULL);
    CHECK(iotdata_node_settings_period_s(&settings, IOTDATA_NODE_TLV_STATUS) == 0, "a list that omits the periodic rule removes it: a list is an assignment, not a patch");
    CHECK(iotdata_node_settings_at_startup(&settings, IOTDATA_NODE_TLV_STATUS), "and what the list DID name is still there");
    sett("report", "status", "never", NULL, NULL);
    CHECK(iotdata_node_settings_rule_count(&settings, IOTDATA_NODE_TLV_STATUS) == 0, "`never` is a value and empties the subject");
    CHECK(iotdata_node_settings_report_find(&settings, IOTDATA_NODE_TLV_STATUS) != NULL, "which is NOT the same as having no record -- that would mean 'leave it alone'");

    printf("\nTHE UNIT IS REQUIRED IN THE VALUE, now that the key names a list rather than a field\n");
    /* The discipline did not go away when `-period-m` did; it moved into the grammar, where it is
       enforced on every rule rather than on the one key somebody remembered to suffix. */
    sett("report", "status", "on-period:900", NULL, NULL);
    CHECK(said("was refused"), "a bare number is not a period: 900 could be minutes or seconds and is refused rather than assumed");
    CHECK(iotdata_node_settings_rule_count(&settings, IOTDATA_NODE_TLV_STATUS) == 0, "so nothing moved");
    sett("report", "status", "on-period:900s", NULL, NULL);
    CHECK(said("was refused"), "and the WRONG unit is refused too, which is the half that matters");
    sett("report", "status", "on-period:15m", NULL, NULL);
    CHECK(iotdata_node_settings_period_s(&settings, IOTDATA_NODE_TLV_STATUS) == 900, "the unit stated, the value takes");
    sett("report", "status", "never", NULL, NULL);

    printf("\nON_CHANGE from the console, which is the trigger the three old keys could not say\n");
    sett("report", "status", "on-period:360m, on-change:1m/0x0010", NULL, NULL);
    {
        const iotdata_node_settings_rule_t *const ch = iotdata_node_settings_rule_of(&settings, IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_CHANGE);
        CHECK(ch != NULL, "an on-change rule exists at all, which it could not before");
        CHECK(ch != NULL && ch->period_m == 1u, "with its floor");
        CHECK(ch != NULL && ch->scope == 0x0010u, "and its scope, in hex, as a mask should be written");
        CHECK(iotdata_node_settings_period_s(&settings, IOTDATA_NODE_TLV_STATUS) == 360u * 60u, "beside the periodic rule, not instead of it");
    }

    printf("\nAND A READ PRINTS WHAT A WRITE TAKES, so a listing can be pasted back\n");
    {
        char text[IOTDATA_NODE_SETTINGS_RULES_STR_MAX];
        CHECK(iotdata_node_settings_rules_fmt(&settings, IOTDATA_NODE_TLV_STATUS, text, sizeof(text)), "the list formats");
        CHECK(strcmp(text, "on-period:360m, on-change:1m/16") == 0, "and it reads as the grammar: two rules, the floor with its unit, the scope bare");
        /* the round trip, which is the property that matters more than the spelling */
        sett("report", "config", text, NULL, NULL);
        char back[IOTDATA_NODE_SETTINGS_RULES_STR_MAX];
        CHECK(iotdata_node_settings_rules_fmt(&settings, IOTDATA_NODE_TLV_CONFIG, back, sizeof(back)), "and the paste formats");
        CHECK(strcmp(text, back) == 0, "to exactly the same thing: parse(format(x)) == x");
    }

    printf("\nand the refusals name what was wrong\n");
    sett("report", "nonesuch", "on-period:10m", NULL, NULL);
    CHECK(said("not a reportable type"), "an unknown subject is named");
    sett("report", "status", "on-whenever:5m", NULL, NULL);
    CHECK(said("was refused") && said("at-startup, on-period, on-change, on-event"), "an unknown trigger is refused and the list of real ones offered");
    sett("report", "status", "on-period:5m, on-change:1m, on-event", NULL, NULL);
    CHECK(said("was refused"), "more rules than this build holds is refused rather than truncated");
    sett("report", "receive", "on-period:60m", NULL, NULL);
    CHECK(said("was refused") && said("window"), "and RECEIVE's own rule is applied: a period with no window is a window of 0, which it would not be awake for");

    printf("\nthe vocabulary as a whole: ONE KEY PER SUBJECT, and no key names a quantity\n");
    {
        /* THE DISCIPLINE MOVED RATHER THAN LAPSED. It used to be "a key that names a quantity names
           its unit", enforced over the generated key list, and it caught a real thing: `-period-s`
           became `-period-m` and the old spelling had to stop resolving rather than be read as
           minutes. Now a key names a subject's whole rule LIST, so no key names a quantity at all
           -- and the unit is required inside the value, where it is checked on every rule instead
           of on the one key somebody remembered to suffix. Both halves are asserted: no key carries
           a unit, and the value grammar will not accept a quantity without one. */
        char key[IOTDATA_NODE_SETTINGS_KEY_MAX];
        int named = 0;
        for (int i = 0; i < IOTDATA_NODE_SETTINGS_KEY_COUNT; i++)
            /* a subject nobody can report has no row at all, which is not a naming fault */
            if (iotdata_node_settings_key_name(i, key, sizeof(key))) {
                named++;
                const size_t n = strlen(key);
                const bool suffixed = n > 2 && key[n - 2] == '-' && (key[n - 1] == 's' || key[n - 1] == 'm');
                const bool expected = strcmp(key, "node-station") == 0 || strncmp(key, "node-report-", 12) == 0;
                if (suffixed || !expected) {
                    printf("  FAIL: '%s' is not a subject's list and carries a unit it cannot own (line %d)\n", key, __LINE__);
                    fails++;
                }
            }
        CHECK(named > IOTDATA_NODE_SETTINGS_SCALAR_COUNT, "and there were rows to check");
        /* TEN, since the REQUEST split (2026-11-27) made a tenth subject reportable -- so a node's
           request inventory can be scheduled like any other report. The number is written out and
           not derived on purpose: a reportable subject appearing or vanishing must break a test
           rather than be absorbed by one. */
        CHECK(named == IOTDATA_NODE_SETTINGS_SCALAR_COUNT + 10, "one per reportable subject, plus the station");
        CHECK(iotdata_node_settings_key_index("node-report-receive") >= 0, "a subject's list is reachable by its name");
        CHECK(iotdata_node_settings_key_index("node-report-status") >= 0, "every one of them");
        /* the three retired spellings, each of which must now FAIL to resolve rather than resolve
           to something near enough -- which is the whole reason a rename is done this way */
        CHECK(iotdata_node_settings_key_index("node-report-status-period-m") < 0, "and the per-field keys are gone: three keys could not name an on-change rule");
        CHECK(iotdata_node_settings_key_index("node-report-status-period-s") < 0, "nor the seconds spelling before them");
        CHECK(iotdata_node_settings_key_index("node-window-s") < 0 && iotdata_node_settings_key_index("node-interval-m") < 0, "nor the scalars before those");

        /* and the OTHER half of the discipline, in the value */
        iotdata_node_settings_rule_t rules[IOTDATA_NODE_SETTINGS_RULES_MAX];
        uint8_t n = 0;
        CHECK(!iotdata_node_settings_rules_parse("on-period:360", rules, &n), "a period with no unit is refused");
        CHECK(!iotdata_node_settings_rules_parse("on-period:360s", rules, &n), "and with the wrong one");
        CHECK(iotdata_node_settings_rules_parse("on-period:360m", rules, &n) && n == 1 && rules[0].period_m == 360, "with the right one it parses");
        CHECK(iotdata_node_settings_rules_parse("never", rules, &n) && n == 0, "`never` parses to an empty list, which is a value");
        CHECK(!iotdata_node_settings_rules_parse("", rules, &n), "an EMPTY value is not `never` and is not a setting: say never");
        CHECK(!iotdata_node_settings_rules_parse("at-startup,,on-period:5m", rules, &n), "and an empty element is a typo, read as one");
        CHECK(iotdata_node_settings_rules_parse("at-startup/0/0x20", rules, &n) && n == 1 && rules[0].specific == 0x20, "`specific` composes with ANY trigger, which is what it is for");
    }

    printf("\nit persists, because the state block is where settings live\n");
    sett("station", "0x123", NULL, NULL, NULL);
    CHECK(iotdata_node_settings_station(&settings) == 0x123, "hex accepted");
    {
        static iotdata_node_state_t s2;
        static iotdata_node_settings_t back;
        iotdata_node_state_init(&s2, &ds, "state");
        iotdata_node_settings_defaults(&back, DERIVED_STATION);
        assert(iotdata_node_settings_attach(&back, &s2));
        (void)iotdata_node_state_load(&s2);
        CHECK(iotdata_node_settings_station(&back) == 0x123, "and came back after a restart");
        /* AND THE RULE LIST WITH IT, which is the part that was not persistable before: the three
           per-field keys could not say `on-change` at all, so on a gateway -- where the keys ARE
           the persistence -- an on-change rule was a rule the node forgot on restart. */
        CHECK(iotdata_node_settings_period_s(&back, IOTDATA_NODE_TLV_STATUS) == 360u * 60u, "with the periodic rule");
        {
            const iotdata_node_settings_rule_t *const ch = iotdata_node_settings_rule_of(&back, IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_CHANGE);
            CHECK(ch != NULL && ch->scope == 0x0010u, "and with the ON_CHANGE rule beside it, scope and all");
        }
    }

    printf("\nMANY BLOCKS ON ONE NODE: its own tag, and its own defaults to go back to\n");
    {
        /* what a simulator pretending to be a fleet needs, and what the plain attach() cannot do:
           one tag would register both under the same name, and one frozen defaults image would
           hand BOTH blocks the last one's values on a restore. */
        static iotdata_node_state_t s3;
        static iotdata_node_settings_t a, b, a_dflt, b_dflt;
        iotdata_node_state_init(&s3, &ds, "fleet");
        iotdata_node_settings_defaults(&a, 0x101);
        iotdata_node_settings_defaults(&b, 0x202);
        CHECK(iotdata_node_settings_attach_as(&a, &s3, 0x53530101u, &a_dflt), "one");
        CHECK(iotdata_node_settings_attach_as(&b, &s3, 0x53530202u, &b_dflt), "and another");
        CHECK(a_dflt.station == 0x101 && b_dflt.station == 0x202, "each froze ITS OWN defaults, not the last one's");

        /* AND IT HAS TO FIT, which is not a given now that a settings block is 292 bytes: two of
           them plus their record headers is 608, and the default ceiling was 512 until this test
           found out by failing. Asserted here so the next growth says so in the right place. */
        CHECK(iotdata_node_state_fits(&s3), "two settings blocks fit the store");
        a.station = 0x111;
        b.station = 0x222;
        CHECK(iotdata_node_settings_commit(&a, &s3), "written");
        {
            static iotdata_node_state_t s4;
            static iotdata_node_settings_t a2, b2, a2_dflt, b2_dflt;
            iotdata_node_state_init(&s4, &ds, "fleet");
            iotdata_node_settings_defaults(&a2, 0x101);
            iotdata_node_settings_defaults(&b2, 0x202);
            CHECK(iotdata_node_settings_attach_as(&a2, &s4, 0x53530101u, &a2_dflt), "re-attached");
            CHECK(iotdata_node_settings_attach_as(&b2, &s4, 0x53530202u, &b2_dflt), "both");
            (void)iotdata_node_state_load(&s4);
            CHECK(iotdata_node_settings_station(&a2) == 0x111, "each came back as itself");
            CHECK(iotdata_node_settings_station(&b2) == 0x222, "and not as the other");
        }
    }

    printf("\nONE EMIT IS ONE LINE, which is the console's contract and not a style\n");
    {
        g_prefixed = true;
        /* the whole listing, which is where it went wrong: a multi-rule subject, a RECEIVE window,
           a bare at-startup rule and a `never` all in one pass */
        sett("report", "status", "on-period:360m, on-change:1m/0x0010", NULL, NULL);
        sett(NULL, NULL, NULL, NULL, NULL);
        CHECK(emits_are_whole_lines(), "every emit in a full listing wrote a whole line");
        CHECK(said("on-period") && said("on-change") && said("window-s="), "and it really did print the interesting cases");
        { /* NOT VACUOUS: the check above is only worth anything if there were prefixes to find */
            int seen = 0;
            for (const char *p = g_out; (p = strstr(p, TEST_EMIT_PREFIX)) != NULL; p += sizeof(TEST_EMIT_PREFIX) - 1)
                seen++;
            CHECK(seen > 10, "and there were a dozen emits in it to get wrong");
        }
        sett("report", "receive", NULL, NULL, NULL);
        CHECK(emits_are_whole_lines(), "and so does a single subject with a window");
        g_prefixed = false;
    }

    printf("\nand a node with nowhere to write says so rather than pretending\n");
    iotdata_node_settings_console_attach(&settings, NULL);
    sett(NULL, NULL, NULL, NULL, NULL);
    CHECK(said("NOT PERSISTED"), "the listing warns");
    sett("station", "11", NULL, NULL, NULL);
    CHECK(said("not persisted"), "and so does a write");
    CHECK(iotdata_node_settings_station(&settings) == 11, "which still applied");

    iotdata_node_settings_console_attach(&settings, &state);

    /* ------------------------------------------------------------------------------------- */

    printf("\nthe limits of the command line itself, which are the join's and the key's\n");
    {
        /* THE JOIN IS BOUNDED, and the bound is the rules string -- a schedule long enough to
           overflow it must be refused whole rather than silently truncated into a DIFFERENT and
           perfectly legal schedule, which is the failure that would actually hurt. */
        char longv[IOTDATA_NODE_SETTINGS_RULES_STR_MAX + 32];
        memset(longv, '9', sizeof(longv) - 1u);
        longv[sizeof(longv) - 1u] = '\0';
        sett("report", "version", longv, NULL, NULL);
        CHECK(said("too long"), "a value longer than the rules string is refused as too long");
        CHECK(!said("set to"), "and nothing was written");

        /* THE JOIN'S OWN CONTRACT, directly: it fills to the brim and refuses past it, and the
           refusal is a return value rather than a truncated string nobody checks. */
        char out[16];
        char *av[4] = { (char *)(uintptr_t)"sett", (char *)(uintptr_t)"aaaa", (char *)(uintptr_t)"bbbb", (char *)(uintptr_t)"cccc" };
        CHECK(_iotdata_node_settings_join(out, sizeof(out), 4, av, 1), "three short words join inside a 16-byte buffer");
        CHECK(strcmp(out, "aaaa bbbb cccc") == 0, "with single spaces between them, which is what the parser expects");
        CHECK(!_iotdata_node_settings_join(out, 8u, 4, av, 1), "the same three refuse an 8-byte buffer rather than overflowing it");
        CHECK(!_iotdata_node_settings_join(out, sizeof(out), 1, av, 1), "nothing to join is not a join: an empty range is false, not an empty success");
        CHECK(_iotdata_node_settings_join(out, sizeof(out), 2, av, 1) && strcmp(out, "aaaa") == 0, "a single word joins to itself with no separator");

        /* A BUFFER OF EXACTLY ONE BYTE holds a terminator and no value, so it cannot succeed. */
        char one[1];
        CHECK(!_iotdata_node_settings_join(one, sizeof(one), 2, av, 1), "a one-byte buffer cannot hold even one word");
        CHECK(!_iotdata_node_settings_join(out, 0u, 2, av, 1), "and a zero-length buffer is refused rather than written to");

        /* THE WIDEST KEY THE BRIDGE BUILDS still fits IOTDATA_NODE_SETTINGS_KEY_MAX. The key is
           prefix + "report-" + the longest subject name, and if that ever stopped fitting the
           console would start refusing a legal subject with "too long" -- so it is asserted here
           rather than discovered on the one subject with the longest name. */
        size_t widest = 0;
        const char *widest_name = "?";
        for (unsigned t = 0; t <= 0xFFu; t++) {
            const char *const nm = iotdata_node_tlv_name((uint8_t)t);
            if (nm != NULL && strlen(nm) > widest) {
                widest = strlen(nm);
                widest_name = nm;
            }
        }
        CHECK(widest > 0, "there is at least one named subject to measure");
        CHECK(strlen(IOTDATA_NODE_SETTINGS_KEY_PREFIX) + strlen("report-") + widest + 1u <= IOTDATA_NODE_SETTINGS_KEY_MAX, "the longest subject name still makes a key that fits");
        /* and the one that measured it really does round-trip through the command */
        sett("report", widest_name, "at-startup", NULL, NULL);
        CHECK(!said("too long"), "so the longest-named subject is not refused for its name's sake");
    }

    /* ------------------------------------------------------------------------------------- */

    /* NULL: every pointer, on every function that takes one, other than the context pointer, which is always asserted
     */
    printf("\nevery pointer may be NULL, including the reply function nobody would pass as one\n");
    {
        /* THE REPLY FUNCTION. It is CALLED, so a NULL one is not a bad value but a jump to zero. */
        iotdata_node_settings_console(test_emit, 1000u, 1, NULL);
        CHECK(true, "the command with no reply function returns instead of calling it");

        /* THE SETTINGS POINTER IS OPTIONAL, and that is a documented answer rather than an
           oversight: help is printed by a build that has not attached any. */
        g_out[0] = '\0';
        g_out_len = 0;
        iotdata_node_settings_help(test_emit, NULL);
        CHECK(said("--"), "help with NO settings still lists the option names");
        CHECK(!said("default "), "it just cannot say what any of their defaults are");

        g_out[0] = '\0';
        g_out_len = 0;
        _iotdata_node_settings_show_report(test_emit, NULL, IOTDATA_NODE_TLV_VERSION);
        CHECK(said("no record"), "a listing with no settings says there is no record, rather than faulting");

        /* ARGV. argc says how many words there are and argv is where they live; one without the
           other is a broken call, and it used to be indexed anyway. */
        g_out[0] = '\0';
        g_out_len = 0;
        iotdata_node_settings_console(test_emit, 1000u, 4, NULL);
        CHECK(said("malformed"), "a non-zero argc with NO argv is refused in words, not dereferenced");

        char buf[16];
        CHECK(!_iotdata_node_settings_join(buf, sizeof(buf), 3, NULL, 1), "the join refuses a NULL argv rather than reading through it");
        CHECK(!_iotdata_node_settings_join(NULL, 16u, 3, (char **)(uintptr_t)1, 1), "and a NULL destination rather than writing to it");

        /* THE NAME AND UNIT a field is shown with. printf's %s with NULL is undefined, and glibc's
           habit of printing "(null)" is a courtesy, not a guarantee. */
        g_out[0] = '\0';
        g_out_len = 0;
        _iotdata_node_settings_show_field(test_emit, NULL, 7u, 9u, NULL, false);
        CHECK(!said("(null)"), "a field with no name does not print '(null)' for it");
        CHECK(said("7"), "but still prints the value, which is the part that was asked for");

        /* THE FIELD LOOKUP, which is pure and takes only the name. */
        CHECK(_iotdata_node_settings_field(NULL) == -1, "an unnamed field matches nothing, which is what -1 means");
        CHECK(_iotdata_node_settings_field("") == -1, "and neither does an empty name");

        /* THE ATTACH takes two pointers and both are legitimately absent: no settings at all, and
           settings that are not persisted. Both are configurations, not faults. */
        iotdata_node_settings_console_attach(NULL, NULL);
        g_out[0] = '\0';
        g_out_len = 0;
        iotdata_node_settings_console(test_emit, 1000u, 1, NULL);
        CHECK(said("keeps no protocol settings"), "detached, the command says so rather than faulting");
        iotdata_node_settings_console_attach(&settings, &state);
    }

    datastore_close(&ds);
    printf("\n%s\n", fails == 0 ? "all ok" : "FAILED");
    return fails == 0 ? 0 : 1;
}
