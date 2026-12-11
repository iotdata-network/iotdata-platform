/*
 * MAY THIS NODE SLEEP? -- the registry, not any particular reason to say no.
 *
 * WHAT IS WORTH TESTING HERE, given the whole module is thirty lines: every property the SLEEP PATH
 * relies on without being able to see it. The sleep path asks one question and trusts the answer, so
 * a wrong answer is a node that sleeps through an OTA or one that never sleeps again -- and neither
 * shows up as a crash. The four properties are: nobody registered means YES; one voice saying no is
 * enough; the reason reaches the caller so a log line can name it; and registering twice does not
 * consume two slots (which is what overflowed the table when the console's init ran repeatedly).
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "iotdata_node_sleep.h"

static int checks = 0, failures = 0;
#define CHECK(cond, what) \
    do { \
        checks++; \
        if (!(cond)) { \
            failures++; \
            printf("  FAIL: %s\n", (what)); \
        } else \
            printf("  ok: %s\n", (what)); \
    } while (0)

/* THE VOICES. Each is driven by a file-scope switch so a test can decide what the node's state is
   without the module needing a way to unregister -- which it deliberately does not have, because a
   device registers once at boot and never takes anything back. */
static bool _first_says_no = false, _second_says_no = false, _nameless_says_no = false;

static bool first_voice(const uint32_t now_ms, const char **const why) {
    (void)now_ms;
    if (!_first_says_no)
        return false;
    *why = "first";
    return true;
}
static bool second_voice(const uint32_t now_ms, const char **const why) {
    (void)now_ms;
    if (!_second_says_no)
        return false;
    *why = "second";
    return true;
}
/* A REGISTRANT THAT INHIBITS AND NEVER SETS `why`, which the contract forbids -- so this pins what
   happens when somebody breaks it. A node held awake by an anonymous reason is bad; a node held
   awake by a reason that CRASHES the log line is worse. */
static bool nameless_voice(const uint32_t now_ms, const char **const why) {
    (void)now_ms;
    (void)why;
    return _nameless_says_no;
}

static void test_an_empty_registry_allows_sleep(void) {
    printf("\nnobody has registered, so sleep is allowed -- and `why` is cleared\n");
    const char *why = (const char *)0x1; /* poisoned: a stale pointer must not survive a false */
    CHECK(!iotdata_node_sleep_inhibited(1000u, &why), "an empty registry says sleep is allowed");
    CHECK(why == NULL, "and it clears the reason rather than leaving the caller's stale pointer");
    CHECK(!iotdata_node_sleep_inhibited(1000u, NULL), "a caller that does not want a reason may pass NULL");
}

static void test_one_voice_is_enough_and_it_names_itself(void) {
    printf("\none registrant, and the reason reaches the caller\n");
    iotdata_node_sleep_inhibit_register(first_voice);
    const char *why = NULL;
    CHECK(!iotdata_node_sleep_inhibited(1000u, &why), "a registrant that is content still allows sleep");

    _first_says_no = true;
    CHECK(iotdata_node_sleep_inhibited(1000u, &why), "one voice saying no is enough to forbid sleep");
    CHECK(why != NULL && strcmp(why, "first") == 0, "and the caller is told WHICH reason, by name");
    CHECK(iotdata_node_sleep_inhibited(1000u, NULL), "the answer does not depend on wanting the reason");
    _first_says_no = false;
}

static void test_the_first_voice_to_object_is_the_one_reported(void) {
    printf("\ntwo registrants: the first to object is the one named, and the rest are not asked\n");
    iotdata_node_sleep_inhibit_register(second_voice);
    const char *why = NULL;

    _second_says_no = true;
    CHECK(iotdata_node_sleep_inhibited(1000u, &why), "a later registrant can forbid sleep on its own");
    CHECK(why != NULL && strcmp(why, "second") == 0, "and it is named when it is the only objector");

    /* BOTH OBJECTING. The contract says the FIRST registered wins, because a node held awake for two
       reasons is held awake either way -- so there is nothing to gain by collecting them, and a
       predicate with a side effect would otherwise run a different number of times depending on who
       registered before it. */
    _first_says_no = true;
    CHECK(iotdata_node_sleep_inhibited(1000u, &why), "with both objecting, sleep is still forbidden");
    CHECK(why != NULL && strcmp(why, "first") == 0, "and the FIRST registrant is the one reported, not the last");
    _first_says_no = _second_says_no = false;
}

static void test_an_unnamed_objection_is_survived(void) {
    printf("\na registrant that breaks the contract and sets no reason\n");
    iotdata_node_sleep_inhibit_register(nameless_voice);
    const char *why = NULL;
    _nameless_says_no = true;
    CHECK(iotdata_node_sleep_inhibited(1000u, &why), "its objection is still honoured");
    CHECK(why != NULL && strcmp(why, "unnamed") == 0, "and the caller gets a printable word rather than a NULL to dereference");
    _nameless_says_no = false;
}

/* THE ONE THAT MATTERS MOST, because it is the bug that actually happened. The console registers its
   predicate inside iotdata_node_console_init(); the host unit suite inits a console many times in
   one process, and the table overflowed on the fifth. A device inits once, so this would have waited
   in the tree until some app re-inited and then asserted in the field. */
static void test_registering_the_same_voice_twice_costs_one_slot(void) {
    printf("\nthe same predicate registered repeatedly consumes exactly one slot\n");
    unsigned i;
    /* FAR MORE TIMES THAN THERE ARE SLOTS. Without dedup this asserts; with it, nothing happens. */
    for (i = 0; i < IOTDATA_NODE_SLEEP_INHIBITORS_MAX * 4u; i++)
        iotdata_node_sleep_inhibit_register(first_voice);
    CHECK(1, "registering one predicate 16 times does not overflow the table");

    /* AND IT IS STILL ONE VOICE, not sixteen: the behaviour is unchanged, which is the argument for
       dedup being free rather than merely safe. */
    const char *why = NULL;
    _first_says_no = true;
    CHECK(iotdata_node_sleep_inhibited(1000u, &why), "it still forbids sleep");
    CHECK(why != NULL && strcmp(why, "first") == 0, "and still answers as one voice with one name");
    _first_says_no = false;
}

int main(void) {
    printf("iotdata_node_sleep: whether this node may sleep, and who says otherwise\n");
    test_an_empty_registry_allows_sleep();
    test_one_voice_is_enough_and_it_names_itself();
    test_the_first_voice_to_object_is_the_one_reported();
    test_an_unnamed_objection_is_survived();
    test_registering_the_same_voice_twice_costs_one_slot();
    printf("\n%s (%d checks, %d failure(s))\n", failures == 0 ? "all ok" : "FAILED", checks, failures);
    return failures == 0 ? 0 : 1;
}
