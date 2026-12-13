// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_control.c - host tests for iotdata_node_control.h.
//
// The property under test throughout is that ONE node driven TWO ways behaves the same: a console
// and an MQTT request must reach the same command, the same arguments and the same bytes. A
// vocabulary that diverges per medium is the failure this header exists to prevent, and it is not
// a failure any single-medium test can see.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
/* the STATUS groups this build has, before status.h seals the set (see the umbrella) */
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

static const iotdata_node_control_command_t *argv_find(iotdata_node_control_args_t *const a, int *const used, int argc, ...) {
    char *v[8];
    va_list ap;
    va_start(ap, argc);
    for (int i = 0; i < argc && i < 8; i++)
        v[i] = va_arg(ap, char *);
    va_end(ap);
    return iotdata_node_control_from_argv(argc, v, a, used);
}

static void test_vocabulary(void) {
    printf("the vocabulary: one set of words, whoever is asking\n");
    CHECK(iotdata_node_control_find("vers") != NULL, "a four-letter primary resolves");
    CHECK(iotdata_node_control_find("mesh-peers-update") != NULL, "and a mesh command");
    CHECK(iotdata_node_control_find("no-such-command") == NULL, "an unknown name does not");
    CHECK(iotdata_node_control_find(NULL) == NULL, "nor NULL");

    /* Every row must name a key the vocabulary knows, or a manager cannot decode what it built --
       AND IN THE VOCABULARY OF THE TYPE IT TRAVELS AS, which is the question that only exists since
       the split (2026-11-27): this used to ask IOTDATA_NODE_TLV_CONTROL for every row. So the check
       goes through iotdata_node_control_tlv() -- the same seam each medium uses -- and asserts
       something it could not before: that a word, its KEY and its TYPE agree.
       AND THE KEY IS NOW c->subject, because the subject IS the key. That makes this check stronger
       than it was for a second reason: the key it verifies is the byte that actually goes on the
       wire, where before it verified a constant the row could not get wrong. */
    for (uint8_t i = 0;; i++) {
        const iotdata_node_control_command_t *const c = iotdata_node_control_at(i);
        if (c == NULL)
            break;
        if (c->arg == IOTDATA_NODE_CONTROL_ARG_REPORTS)
            continue; /* names no single subject: it asks for all of them */
        if (c->subject >= IOTDATA_NODE_SUBJECT_PROPRIETARY)
            continue; /* the implementer's half is unnameable here, by design */
        const uint8_t tlv = iotdata_node_control_tlv(c);
        if (iotdata_node_tlv_key_name(tlv, c->subject) == NULL) {
            printf("  FAIL: %s emits key 0x%02X, which is not a subject %s admits\n", c->name, c->subject, iotdata_node_tlv_name(tlv) ? iotdata_node_tlv_name(tlv) : "?");
            fails++;
        }
    }
    /* EVERY PLATFORM WORD TRAVELS AS REQUEST SINCE 2026-12-06, question and verb alike, which is the
       half of the migration that moved the TRANSPORT (the first half moved the verbs' subjects to
       0x40 and up and left them in CONTROL, so CONTROL was still the verb channel). What tells a
       question from a verb is the SUBJECT'S RANGE, asserted just below, and no longer the type. */
    CHECK(iotdata_node_control_tlv(iotdata_node_control_find("vers")) == (uint8_t)IOTDATA_NODE_TLV_REQUEST, "a question travels as a REQUEST");
    CHECK(iotdata_node_control_tlv(iotdata_node_control_find("boot")) == (uint8_t)IOTDATA_NODE_TLV_REQUEST, "and so does a verb, now that the platform owns one type and not two");
    CHECK(iotdata_node_control_tlv(iotdata_node_control_find("reports")) == (uint8_t)IOTDATA_NODE_TLV_REQUEST, "`reports` is a pile of questions, so it is a REQUEST too");
    CHECK(iotdata_node_control_tlv(NULL) == (uint8_t)IOTDATA_NODE_TLV_NONE, "and a word nobody resolved travels as nothing encodeable, rather than quietly as a command");

    /* NOT ONE PLATFORM COMMAND TRAVELS AS CONTROL, and that is the whole claim: CONTROL is the
       application's type, all 256 keys of it, and nothing in this table may allocate one. A single
       row left behind would make the claim false and is exactly what this loop is here to catch. */
    unsigned verbs = 0, questions = 0;
    for (uint8_t i = 0;; i++) {
        const iotdata_node_control_command_t *const c = iotdata_node_control_at(i);
        if (c == NULL)
            break;
        if (iotdata_node_control_tlv(c) == (uint8_t)IOTDATA_NODE_TLV_CONTROL) {
            printf("  FAIL: %s still travels as CONTROL, which is the application's type\n", c->name);
            fails++;
        }
        if (c->arg != IOTDATA_NODE_CONTROL_ARG_REPORTS) {
            if (iotdata_node_subject_has_action(c->subject))
                verbs++;
            else
                questions++;
        }
    }
    CHECK(verbs > 0 && questions > 0, "and the table holds both kinds, so the check above is not passing by being empty");

    /* THE RANGE IS THE DISCRIMINATOR, said as an invariant over the whole table rather than about
       one row: a verb's subject is a subsystem and a question's is a reportable type. */
    for (uint8_t i = 0;; i++) {
        const iotdata_node_control_command_t *const c = iotdata_node_control_at(i);
        if (c == NULL)
            break;
        if (c->arg == IOTDATA_NODE_CONTROL_ARG_REPORTS || c->subject >= IOTDATA_NODE_SUBJECT_PROPRIETARY)
            continue;
        if (iotdata_node_subject_has_action(c->subject) == iotdata_node_tlv_is_reportable(c->subject)) {
            printf("  FAIL: %s has subject 0x%02X, which is both a subsystem and a report type, or neither\n", c->name, c->subject);
            fails++;
        }
    }
}

/* THE THREE OUTCOMES, AND THE WORD FOR EACH -- `result_of()` had no assertion anywhere and ten
 * production references across every app (doc/node.md finding 29), which is the worst ratio in the
 * audit. It is one line, and it decides the word every node sends back for a control command.
 *
 * WHAT IT IS FOR: a module whose own handler answers the narrower question "was it mine?" with a
 * bool. The axis matters because the values are chosen to survive that conversion -- UNKNOWN is 0
 * and DONE is 1, so an older handler's false/true still mean what they meant -- and REFUSED is the
 * one a bool CANNOT express, which is exactly why a module with no refusal to express may use this
 * and a module with one may not. Asserting the numbering states that compatibility as a
 * requirement rather than leaving it in a comment beside the enum.
 *
 * AND THE WORDS ARE OPERATOR-FACING: "refused" is deliberately not "failed" (nothing failed), and
 * an unknown command does not come back as an error either. A rename here changes what an operator
 * reads on three channels at once, so it is pinned by text. */
static void test_results(void) {
    printf("\nthe three outcomes a command has, and the word an operator reads\n");
    CHECK(iotdata_node_control_result_of(true) == IOTDATA_NODE_CONTROL_RESULT_DONE, "a handler that claimed the command is DONE");
    CHECK(iotdata_node_control_result_of(false) == IOTDATA_NODE_CONTROL_RESULT_UNKNOWN, "and one that did not is UNKNOWN -- never REFUSED, which a bool cannot mean");
    CHECK(iotdata_node_control_result_of(false) != IOTDATA_NODE_CONTROL_RESULT_REFUSED, "so a module with nothing to refuse can never accidentally refuse");
    CHECK((int)IOTDATA_NODE_CONTROL_RESULT_UNKNOWN == 0 && (int)IOTDATA_NODE_CONTROL_RESULT_DONE == 1, "unknown is 0 and done is 1, so a handler still returning a bool keeps its meaning");
    CHECK(strcmp(iotdata_node_control_result_name(IOTDATA_NODE_CONTROL_RESULT_DONE), "ok") == 0, "done reads as ok");
    CHECK(strcmp(iotdata_node_control_result_name(IOTDATA_NODE_CONTROL_RESULT_REFUSED), "refused") == 0, "refused reads as refused, not as failed -- nothing failed");
    CHECK(strcmp(iotdata_node_control_result_name(IOTDATA_NODE_CONTROL_RESULT_UNKNOWN), "not implemented here") == 0, "and unknown says where it is not implemented, which is the honest answer a build without the module can give");
    CHECK(strcmp(iotdata_node_control_result_name((iotdata_node_control_result_t)77), "not implemented here") == 0, "a result nobody taught this table about reads as unknown rather than as done");
}

static void test_app_commands(void) {
    printf("a device adds its own, and cannot take a word that is taken\n");
    static const iotdata_node_control_command_t app[] = {
        /* a TSA's own, on a proprietary SUBJECT -- which the old derived scheme could not reach */
        { "calibrate", IOTDATA_NODE_TLV_CONTROL, 0x80, 0x10, IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
        { "boot", IOTDATA_NODE_TLV_CONTROL, 0x80, 0x11, IOTDATA_NODE_CONTROL_ARG_NONE, 0 }, /* redefining a built-in */
        /* AND THE SAME THING SPELLED THE DOCUMENTED WAY, which is the entry an application actually
           writes: `_APP(key)` is the app's half of the table macros and is the only one the header
           does NOT #undef, precisely so a device can spell this. It is here to be COMPILED -- the
           recipe at iotdata_node_control_init() is the one documented road to a named application
           verb (I.20, kept and documented 2026-12-07 rather than deleted), and a documented road
           nothing drives rots silently. If a tidy-up ever folds `_APP` into the #undef block
           beside its two siblings, this line stops building and says so. */
        { "measure", _APP(0x00), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    };
    iotdata_node_control_init(app, (uint8_t)(sizeof(app) / sizeof(app[0])));

    /* THE SHAPE `_APP` PRODUCES, asserted rather than assumed: an application command carries its
       own KEY as the subject and NO action, because the platform never looks inside its value. That
       is what distinguishes it from the proprietary-subject entries above, which do carry one. */
    const iotdata_node_control_command_t *const m = iotdata_node_control_find("measure");
    CHECK(m != NULL && iotdata_node_control_tlv(m) == (uint8_t)IOTDATA_NODE_TLV_CONTROL, "an _APP entry travels as CONTROL, which is the application's half of the split");
    CHECK(m != NULL && m->subject == 0x00 && m->action == 0, "carrying the app's own key as the subject, and no action for the platform to read");

    const iotdata_node_control_command_t *const c = iotdata_node_control_find("calibrate");
    CHECK(c != NULL && c->subject == 0x80 && c->action == 0x10, "the device's own command is found");
    /* built-ins are searched FIRST: an application must not leave an operator holding a word that
       means something else on this node than on every other one */
    const iotdata_node_control_command_t *const b = iotdata_node_control_find("boot");
    CHECK(b != NULL && b->subject == IOTDATA_NODE_SUBJECT_NODE && b->action == IOTDATA_NODE_ACTION_NODE_REBOOT, "and cannot shadow `boot`");

    /* the walk covers both, so help and completion see the device's commands too */
    bool saw_app = false, saw_builtin = false;
    for (uint8_t i = 0;; i++) {
        const iotdata_node_control_command_t *const w = iotdata_node_control_at(i);
        if (w == NULL)
            break;
        if (strcmp(w->name, "calibrate") == 0)
            saw_app = true;
        if (strcmp(w->name, "vers") == 0)
            saw_builtin = true;
    }
    CHECK(saw_app && saw_builtin, "the walk yields built-ins and the device's own");
    iotdata_node_control_init(NULL, 0);
    CHECK(iotdata_node_control_find("calibrate") == NULL, "and they go when the device deregisters");
}

static void test_console(void) {
    printf("a console: argv joined, longest match first\n");
    iotdata_node_control_args_t a;
    int used = 0;

    const iotdata_node_control_command_t *c = argv_find(&a, &used, 3, "diag", "bbox", "enable");
    CHECK(c != NULL && strcmp(c->name, "diag-bbox-enable") == 0, "`diag bbox enable` is diag-bbox-enable");
    CHECK(used == 3, "three words were the name");

    /* the SAME command typed the other way -- neither spelling is a second vocabulary */
    c = argv_find(&a, &used, 1, "diag-bbox-enable");
    CHECK(c != NULL && strcmp(c->name, "diag-bbox-enable") == 0, "and so is `diag-bbox-enable`");

    /* the longest match matters: the trailing words here are ARGUMENTS, and a greedy join would
       go looking for a command called mesh-peers-update-0x537-remove */
    c = argv_find(&a, &used, 5, "mesh", "peers", "update", "0x537", "remove");
    CHECK(c != NULL && strcmp(c->name, "mesh-peers-update") == 0, "the name stops where the arguments start");
    CHECK(used == 3, "three words of name");
    CHECK(a.station == 0x537, "the station was read");
    CHECK(a.action == IOTDATA_NODE_CONTROL_MESH_PEER_NONE, "and `remove` is the action");

    /* `node filters update|clear` USED TO BE CHECKED HERE and the commands are retired (2026-12-06):
       the filter policy is SETTINGS key FILTER, written with `sett-set filter=...`, so neither the
       filter action words nor the all/manual/auto scope has a CONTROL form any more. `node filters
       dump` remains and takes no argument. */
    CHECK(argv_find(&a, &used, 5, "node", "filters", "update", "0xABC", "block") == NULL, "the filter write is not a command any more");
    CHECK(argv_find(&a, &used, 4, "node", "filters", "clear", "manual") == NULL, "nor is the filter clear");
    c = argv_find(&a, &used, 3, "node", "filters", "dump");
    CHECK(c != NULL && strcmp(c->name, "node-filters-dump") == 0, "but the dump stays: it is a question, not a change");
    c = argv_find(&a, &used, 2, "stat", "mesh");
    CHECK(c != NULL && a.scope_status == IOTDATA_NODE_STATUS_SCOPE_MESH, "`stat mesh` scopes the status");

    /* CONTENT'S SCOPE AND ITS SELECTION, positionally (NOTES_CONTENT §15). The id goes AFTER the
       scope because the wire puts it there -- the selection is [scope][id:u24] -- so naming an
       object without a scope is not a shorthand this could accept. */
    c = argv_find(&a, &used, 1, "cont");
    CHECK(c != NULL && a.scope_content == IOTDATA_NODE_CONTENT_SCOPE_ITEMS && a.content == 0u, "`cont` alone is the unqualified question: everything held");
    c = argv_find(&a, &used, 2, "cont", "manifests");
    CHECK(c != NULL && a.scope_content == IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, "`cont manifests` asks the other scope");
    c = argv_find(&a, &used, 2, "cont", "content");
    CHECK(c != NULL && a.scope_content == IOTDATA_NODE_CONTENT_SCOPE_ITEMS, "and `content` is accepted for `items`, because that is the question out loud");
    c = argv_find(&a, &used, 3, "cont", "manifests", "1a2b3c");
    CHECK(c != NULL && a.scope_content == IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS && a.content == 0x1a2b3cu && a.contents_count == 1u, "and one object within a scope");
    CHECK(argv_find(&a, &used, 2, "cont", "1a2b3c") == NULL, "an id with no scope does not parse: the scope is what positions it");
    CHECK(argv_find(&a, &used, 2, "cont", "sideways") == NULL, "nor does a scope that is not a scope -- a lenient resolver would have made it `items`");

    /* A SET, ONE WORD PER ID (§15 step 3). `content` stays the FIRST of them, exactly as `target`
       is the first of `targets`, so every command that wants one id reads what it always read. */
    c = argv_find(&a, &used, 4, "cont", "items", "1a2b3c", "4d5e6f");
    CHECK(c != NULL && a.contents_count == 2u && a.contents[0] == 0x1a2b3cu && a.contents[1] == 0x4d5e6fu, "two ids is a set of two");
    CHECK(c != NULL && a.content == a.contents[0], "and `content` is the first of them");
    c = argv_find(&a, &used, 3, "cont", "items", "0");
    CHECK(c != NULL && a.contents_count == 0u, "a ZERO names nothing, so it asks the unqualified question rather than one about nothing");
    CHECK(argv_find(&a, &used, 4, "cont", "items", "1a2b3c", "sideways") == NULL, "one bad id rejects the whole selection: a subset is a different question");
    {
        /* MORE THAN FIT IS REFUSED, not truncated -- a selection cut down to size would be answered
           in full, and the answer would describe a question nobody asked. */
        char *many[2 + IOTDATA_NODE_CONTROL_CONTENTS_MAX + 1];
        many[0] = (char *)(uintptr_t)"cont";
        many[1] = (char *)(uintptr_t)"items";
        for (size_t i = 0; i < (size_t)IOTDATA_NODE_CONTROL_CONTENTS_MAX + 1u; i++)
            many[2 + i] = (char *)(uintptr_t)"1a2b3c";
        iotdata_node_control_args_t ma;
        CHECK(iotdata_node_control_from_argv(2 + IOTDATA_NODE_CONTROL_CONTENTS_MAX, many, &ma, NULL) != NULL && ma.contents_count == IOTDATA_NODE_CONTROL_CONTENTS_MAX, "as many ids as fit parse");
        CHECK(iotdata_node_control_from_argv(2 + IOTDATA_NODE_CONTROL_CONTENTS_MAX + 1, many, &ma, NULL) == NULL, "and one more does not parse at all");
    }

    /* the trap in longest-match: `mesh peers` IS a command (the request), so a mistyped or legacy
       removal must not quietly resolve to it with the two words dropped on the floor */
    CHECK(argv_find(&a, &used, 4, "mesh", "peers", "remove", "0x537") == NULL, "words that cannot belong to the name reject it");
    CHECK(argv_find(&a, &used, 3, "diag", "enable", "please") == NULL, "an argument to a command that takes none");
    CHECK(argv_find(&a, &used, 4, "mesh", "filters", "clear", "sideways") == NULL, "a scope that is not a scope");
    CHECK(argv_find(&a, &used, 4, "mesh", "peers", "update", "everyone") == NULL, "an update with no station");
    CHECK(argv_find(&a, &used, 5, "mesh", "peers", "update", "0x537", "sideways") == NULL, "an action that is not an action");
    CHECK(argv_find(&a, &used, 4, "mesh", "peers", "update", "0x537") != NULL, "but the station alone is enough");

    /* THE SIGNATURE STREAM IS MANDATORY WHERE A PERSON TYPES IT and forgiving everywhere below --
       §3 makes it "mandatory to provide, optional to use", and this is the half that provides. A
       manifest with no stream behind it is not supposed to exist, so an offer typed without one
       does not resolve at all rather than quietly carrying 0. */
    CHECK(argv_find(&a, &used, 3, "content", "manifest", "1a2b3c") == NULL, "an offer with no signature stream is not a command");
    c = argv_find(&a, &used, 4, "content", "manifest", "1a2b3c", "1a2b3d");
    CHECK(c != NULL && a.content == 0x1a2b3cu && a.content_sig == 0x1a2b3du, "naming one resolves, id then stream");
    CHECK(c != NULL && a.content_expiry_m == IOTDATA_CONTENT_EXPIRY_INDEFINITE, "and an unsaid expiry OFFERS rather than revokes");
    /* `self` is the deliberate zero: a signature stream's own manifest names no stream, because
       hashing the hashes would recurse without end. Saying so is allowed; forgetting is not. */
    c = argv_find(&a, &used, 4, "content", "manifest", "1a2b3c", "self");
    CHECK(c != NULL && a.content_sig == IOTDATA_CONTENT_SIG_NONE, "`self` says it IS one");
    CHECK(argv_find(&a, &used, 4, "content", "manifest", "1a2b3c", "sideways") == NULL, "and a word that is neither is refused");
    c = argv_find(&a, &used, 7, "content", "manifest", "1a2b3c", "1a2b3d", "img", "1440", "11");
    CHECK(c != NULL && a.content_expiry_m == 1440u && a.content_encoding == 0x11u && strcmp(a.content_name, "img") == 0, "then name, expiry and encoding in order");
    /* the audience is optional, because an advertisement is normally for everybody */
    c = argv_find(&a, &used, 3, "content", "advertise", "1a2b3c");
    CHECK(c != NULL && a.station == 0u, "an advertisement with no audience leaves the field unsaid");
    c = argv_find(&a, &used, 4, "content", "advertise", "1a2b3c", "0x57d");
    CHECK(c != NULL && a.station == 0x57Du, "and a named one is read");

    /* A STATION IS THE WHOLE WORD OR IT IS NOT A STATION. `57d` is how every log line and every
       MQTT topic in this system spells 0x57D, and it used to parse as decimal 57 and send the
       command to a different node in silence. Decimal stays the default -- changing that would
       redirect existing scripts -- so what is refused is the ambiguous spelling. */
    /* THE VEHICLE IS `mesh peers update` and it is incidental: these checks are about how a STATION
       WORD parses, and they rode on `node filters update` until that command retired. Any command
       taking ARG_STATION_ACTION proves the same thing. */
    CHECK(argv_find(&a, &used, 4, "mesh", "peers", "update", "57d") == NULL, "a bare hex station is refused, not read as 57");
    c = argv_find(&a, &used, 4, "mesh", "peers", "update", "0x57d");
    CHECK(c != NULL && a.station == 0x57Du, "with the 0x it is the station it looks like");
    c = argv_find(&a, &used, 4, "mesh", "peers", "update", "1405");
    CHECK(c != NULL && a.station == 0x57Du, "and decimal still means decimal: the same node");
    /* and a leading zero is not octal: `057` was station 47 under strtol's base 0 */
    c = argv_find(&a, &used, 4, "mesh", "peers", "update", "057");
    CHECK(c != NULL && a.station == 57u, "a leading zero is decimal, not octal");
    CHECK(argv_find(&a, &used, 4, "mesh", "peers", "update", "12abc") == NULL, "and trailing rubbish is refused rather than ignored");

    CHECK(argv_find(&a, &used, 1, "nonesuch") == NULL, "an unknown verb resolves to nothing");
    CHECK(argv_find(&a, &used, 2, "mesh", "nonesuch") == NULL, "and so does an unknown subcommand");
    /* absent target is BROADCAST, as it is over MQTT: "this command, to whoever hears it" */
    c = argv_find(&a, &used, 1, "vers");
    CHECK(c != NULL && a.target == IOTDATA_STATION_BROADCAST, "no target named means broadcast");
}

/* EVERY COMMAND IN THE TABLE MUST BUILD, into a buffer sized by IOTDATA_NODE_CONTROL_BUILD_MAX.
   That is the guard the two stale hand-counted bounds needed: a number living in an application
   cannot notice that this table grew, and both times it did not -- `* update <station> <action>`
   overflowed by two bytes, and MANIFEST by twenty. Walking the vocabulary cannot go stale. */
static void test_every_command_builds(void) {
    printf("the whole vocabulary packs into the bound it publishes\n");
    iotdata_node_control_args_t a = { 0 };
    a.target = IOTDATA_STATION_BROADCAST;
    a.station = 0x057Du;
    a.content = 0x001003u;
    a.content_sig = 0x001004u;
    a.content_expiry_m = 1440u;
    a.content_encoding = 0x11u;
    a.scope_filter = IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_ALL;
    /* THE WORST CASE IS THE WIDEST NAME, because that is what the bound is sized for: a name one
       byte over is the whole of what went wrong. */
    memset(a.content_name, 'z', sizeof(a.content_name) - 1u);
    a.content_name[sizeof(a.content_name) - 1u] = '\0';

    int n = 0;
    for (uint8_t i = 0;; i++) {
        const iotdata_node_control_command_t *const c = iotdata_node_control_at(i);
        if (c == NULL)
            break;
        uint8_t buf[IOTDATA_NODE_CONTROL_BUILD_MAX];
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        const bool ok = iotdata_node_control_build(&kv, c, &a);
        if (!ok || kv.overflow) {
            printf("  FAIL: '%s' does not build into %u bytes (len=%u overflow=%d)\n", c->name, (unsigned)IOTDATA_NODE_CONTROL_BUILD_MAX, (unsigned)kv.len, (int)kv.overflow);
            fails++;
        }
        n++;
    }
    CHECK(n > 20, "the whole table was walked, not an empty one");
    /* AND THE BOUND IS NOT SILLY: a buffer one byte short of it must actually fail for the widest
       command, or the number is bigger than it needs to be and proves nothing. */
    const iotdata_node_control_command_t *const widest = iotdata_node_control_find("content-manifest");
    CHECK(widest != NULL, "the widest command is in the table");
    if (widest != NULL) {
        uint8_t tight[IOTDATA_NODE_CONTROL_BUILD_MAX - 1u];
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, tight, sizeof(tight));
        CHECK(!iotdata_node_control_build(&kv, widest, &a) || kv.overflow, "one byte short of the bound is not enough");
    }
}

/* THE point of the header: two media, one result. */
static void test_media_agree(void) {
    printf("two media, identical bytes\n");
#if !defined(IOTDATA_NO_JSON)
    static const struct {
        const char *json;
        int argc;
        const char *argv[8]; /* `content manifest <id> <name> <expiry> <enc> <sig>` is the longest */
    } cases[] = {
        { "{\"cmd\":\"mesh-peers-update\",\"station\":\"0x537\",\"action\":\"remove\"}", 5, { "mesh", "peers", "update", "0x537", "remove" } },
        { "{\"cmd\":\"node-filters-dump\"}", 3, { "node", "filters", "dump" } },
        { "{\"cmd\":\"diag-bbox-enable\"}", 3, { "diag", "bbox", "enable" } },
        { "{\"cmd\":\"stat\",\"scope\":\"mesh\"}", 2, { "stat", "mesh" } },
        { "{\"cmd\":\"vers\"}", 1, { "vers" } },
        /* A KEY SELECTION, which is the one argument whose words belong to the SUBJECT rather than
           to this layer -- so the two media resolving it to the same bytes is what proves the
           resolution happens in one place (the key table) and not twice. A JSON STRING and a JSON
           ARRAY are both accepted, for the reason `target` and `content` already are. */
        { "{\"cmd\":\"vers\",\"keys\":\"serial\"}", 2, { "vers", "serial" } },
        { "{\"cmd\":\"vers\",\"keys\":\"serial,image\"}", 3, { "vers", "serial", "image" } },
        { "{\"cmd\":\"vers\",\"keys\":[\"serial\",\"image\"]}", 3, { "vers", "serial", "image" } },
        /* and the spelling rule is the key table's: case and -/_ do not matter, through either */
        { "{\"cmd\":\"vers\",\"keys\":\"SERIAL\"}", 2, { "vers", "Serial" } },
        { "{\"cmd\":\"sett\",\"keys\":\"station\"}", 2, { "sett", "station" } },
        { "{\"cmd\":\"sett\"}", 1, { "sett" } },
        /* THE OFFERS HALF, which is the one place the two media take the same fields in different
           SHAPES: a console reads four optional words positionally, a request names them. Identical
           bytes is the only thing that keeps those two readings honest. */
        { "{\"cmd\":\"content-manifest\",\"content\":\"1a2b3c\",\"name\":\"img\",\"expiry\":1440,\"encoding\":\"11\",\"sig\":\"1a2b3d\"}", 7, { "content", "manifest", "1a2b3c", "1a2b3d", "img", "1440", "11" } },
        /* and with everything optional left out, so the DEFAULTS have to agree too -- an omitted
           expiry must mean indefinite through both, never the zero that revokes */
        /* `self` is how a signature stream's OWN manifest says it names none -- the field cannot
           be omitted, but it can deliberately be zero. */
        { "{\"cmd\":\"content-manifest\",\"content\":\"1a2b3c\",\"sig\":\"0\"}", 4, { "content", "manifest", "1a2b3c", "self" } },
        { "{\"cmd\":\"content-manifest\",\"content\":\"1a2b3c\",\"name\":\"img\",\"expiry\":\"indefinite\",\"sig\":\"1a2b3d\"}", 6, { "content", "manifest", "1a2b3c", "1a2b3d", "img", "indefinite" } },
        { "{\"cmd\":\"content-advertise\",\"content\":\"1a2b3c\",\"station\":\"0x57d\"}", 4, { "content", "advertise", "1a2b3c", "0x57d" } },
        /* no audience named: everybody, which is what an advertisement normally is */
        { "{\"cmd\":\"content-advertise\",\"content\":\"1a2b3c\"}", 3, { "content", "advertise", "1a2b3c" } },
        { "{\"cmd\":\"content-revoke\",\"content\":\"1a2b3c\"}", 3, { "content", "revoke", "1a2b3c" } },
        /* FETCH, which exists because a sleeping node has no other door onto "start now": reaching
           a sensor's console resets it, and a reset discards the heard offer the fetch would name.
           Here for the same reason every other content verb is -- the two media must resolve to
           identical bytes, or a manager and a console disagree about what was asked. */
        { "{\"cmd\":\"content-fetch\",\"content\":\"1a2b3c\"}", 3, { "content", "fetch", "1a2b3c" } },
        { "{\"cmd\":\"content-manifests\"}", 2, { "content", "manifests" } },
        /* §15's two scopes, through both media: `cont manifests` asks a node OVER THE AIR what it
           offers, where `content manifests` above prints to the node's own console. */
        { "{\"cmd\":\"cont\",\"scope\":\"manifests\"}", 2, { "cont", "manifests" } },
        { "{\"cmd\":\"cont\",\"scope\":\"items\",\"content\":\"1a2b3c\"}", 3, { "cont", "items", "1a2b3c" } },
        /* A SET: an ARRAY in JSON, a word per id at a console -- the two spellings `target` already
           has, and one object must not have to be written as a list of one. */
        { "{\"cmd\":\"cont\",\"scope\":\"items\",\"content\":[\"1a2b3c\",\"4d5e6f\"]}", 4, { "cont", "items", "1a2b3c", "4d5e6f" } },
        { "{\"cmd\":\"cont\",\"scope\":\"manifests\",\"content\":[\"1a2b3c\"]}", 3, { "cont", "manifests", "1a2b3c" } },
        { "{\"cmd\":\"cont\"}", 1, { "cont" } },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cJSON *const root = cJSON_Parse(cases[i].json);
        iotdata_node_control_args_t ja, ca;
        const iotdata_node_control_command_t *const jc = iotdata_node_control_encode_json(root, &ja);
        char *v[8];
        for (int k = 0; k < cases[i].argc; k++)
            v[k] = (char *)(uintptr_t)cases[i].argv[k];
        const iotdata_node_control_command_t *const cc = iotdata_node_control_from_argv(cases[i].argc, v, &ca, NULL);
        if (jc == NULL || cc == NULL || jc != cc) {
            printf("  FAIL: %s resolved differently by the two media\n", cases[i].json);
            fails++;
            cJSON_Delete(root);
            continue;
        }
        uint8_t jb[64], cb[64];
        iotdata_kvr_t jk, ck;
        iotdata_kvr_init(&jk, jb, sizeof(jb));
        iotdata_kvr_init(&ck, cb, sizeof(cb));
        (void)iotdata_node_control_build(&jk, jc, &ja);
        (void)iotdata_node_control_build(&ck, cc, &ca);
        if (jk.len != ck.len || memcmp(jb, cb, jk.len) != 0) {
            printf("  FAIL: %s built different bytes from the console form\n", cases[i].json);
            fails++;
        }
        cJSON_Delete(root);
    }
#else
    printf("  (skipped: built without JSON, so there is only one medium here)\n");
#endif
}

/* WHAT A CONTENT REQUEST ACTUALLY PUTS ON THE AIR, because the selection is positional and the
   one thing that can go wrong is silent: a dropped leading zero slides every id a byte left and
   the node reads the first third of the first one as a scope. */
static void test_content_request_bytes(void) {
    printf("a CONTENT request carries [scope][id...], and the zero scope is not dropped when an id follows\n");
    const iotdata_node_control_command_t *const c = iotdata_node_control_find("cont");
    CHECK(c != NULL, "`cont` is in the table");
    if (c == NULL)
        return;

    struct {
        uint8_t scope;
        uint8_t ids_n;
        uint32_t ids[3];
        uint8_t vlen;
        uint8_t want[11];
        const char *why;
    } cases[] = {
        /* THE SUBJECT IS NO LONGER IN THE VALUE (2026-11-27): it is the kvr KEY, asserted below, so
           every `want' here is one byte shorter than it was and the unqualified case is EMPTY. */
        { IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0u, { 0u }, 0u, { 0u }, "no scope, no id: an EMPTY value, which the seam reads as everything" },
        { IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, 0u, { 0u }, 1u, { IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS }, "a scope and no id" },
        { IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 1u, { 0x1a2b3cu }, 4u, { 0x00u, 0x1au, 0x2bu, 0x3cu }, "AND THE ZERO SCOPE GOES, because the id's meaning is its position" },
        { IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, 1u, { 0x1a2b3cu }, 4u, { 0x01u, 0x1au, 0x2bu, 0x3cu }, "one manifest, by id" },
        /* A SET IS THE SAME BYTES, REPEATED, with no count and no separator: the length says how
           many, which is the one arithmetic that cannot disagree with the payload. */
        { IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 2u, { 0x1a2b3cu, 0x4d5e6fu }, 7u, { 0x00u, 0x1au, 0x2bu, 0x3cu, 0x4du, 0x5eu, 0x6fu }, "two ids, back to back, in the order given" },
        { IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, 3u, { 0x1a2b3cu, 0x4d5e6fu, 0x001005u }, 10u, { 0x01u, 0x1au, 0x2bu, 0x3cu, 0x4du, 0x5eu, 0x6fu, 0x00u, 0x10u, 0x05u }, "and three in the other scope" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        iotdata_node_control_args_t a = { 0 };
        a.target = IOTDATA_STATION_BROADCAST;
        a.scope_content = cases[i].scope;
        a.contents_count = cases[i].ids_n;
        for (uint8_t k = 0; k < cases[i].ids_n; k++)
            a.contents[k] = cases[i].ids[k];
        a.content = a.contents[0];
        uint8_t buf[IOTDATA_NODE_CONTROL_BUILD_MAX];
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        CHECK(iotdata_node_control_build(&kv, c, &a) && !kv.overflow, "it builds");
        size_t cur = 0;
        uint8_t key = 0, vlen = 0;
        const uint8_t *val = NULL;
        CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen), "one pair");
        CHECK(key == IOTDATA_NODE_TLV_CONTENT, "the key is the SUBJECT, which here is the content store");
        CHECK(iotdata_node_control_tlv(c) == (uint8_t)IOTDATA_NODE_TLV_REQUEST, "and it travels as the REQUEST TLV, not CONTROL: a read is not a verb");
        CHECK(vlen == cases[i].vlen && val != NULL && memcmp(val, cases[i].want, vlen) == 0, cases[i].why);
    }
}

/* THE INVENTORY IS TWO INVENTORIES SINCE THE SPLIT (2026-11-27): REQUEST answers what you may ASK
   and CONTROL what you may TELL, and each is its own TLV's own report.
   AND EACH IS KEYED BY SUBJECT, which is what makes the selection worth asserting at all. It used
   to be ONE report with two keys and a selection that picked a half; then two reports with one key
   each, where a selection had that key to pick and nothing else. Now the selection is a list of
   SUBJECTS, so `requ version status' and `ctrl mesh' are real narrowings and the rule that a
   selection naming something the report has nothing for comes back EMPTY rather than whole has
   something to bite on. That is what most of this test now checks. */
static void test_report(void) {
    printf("the reports: what a node says it can be asked, and what it says it accepts\n");
    static const uint8_t own[] = { IOTDATA_NODE_SUBJECT_MESH, 0x7F }; /* one (subject, action) pair */
    uint8_t buf[128];
    iotdata_kvr_t kv;
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;

    /* --- REQUEST's report: BOTH HALVES, since the verbs travel here (2026-12-06) --------------
     *
     * It took no report struct while the answer was only the askable set -- "what you may ask is
     * the protocol's, so an application has nothing to add" -- and the VERBS are the device's, so
     * now it does. What it emits is two kinds of entry in one list:
     *
     *     key < 0x40, EMPTY value    "you may ask me for this"
     *     key >= 0x40, one byte      "you may tell me to do this"
     *
     * AND THE SHAPE MATCHES THE RANGE, which is the property that makes one list safe for both: an
     * askable subject with no value and a verb with its action are the same two shapes a request
     * and a command take on the way IN, so "you may ask me for this" and "tell me all of this" stay
     * the same two bytes in opposite directions. */
    const iotdata_node_control_report_t meshy = { .actions = own, .actions_count = (uint8_t)(sizeof(own) / 2u) };
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    const int rqlen = iotdata_node_request_encode(&kv, &meshy, NULL, 0);
    CHECK(rqlen > 0, "the inventory packs");
    uint8_t seen = 0, askables = 0, verbs = 0;
    bool status = false, dup = false, reboot = false, mine = false, bad_shape = false;
    uint8_t keys_seen[32] = { 0 };
    cur = 0;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen)) {
        seen++;
        if (iotdata_node_subject_has_action(key)) {
            verbs++;
            if (vlen != 1)
                bad_shape = true; /* a verb is exactly one action byte under its subject */
        } else {
            askables++;
            if (vlen != 0)
                bad_shape = true; /* an inventory STATES a subject, it does not answer one */
            if (key < sizeof(keys_seen) && keys_seen[key]++)
                dup = true;
        }
        if (key == IOTDATA_NODE_TLV_STATUS)
            status = true;
        if (key == IOTDATA_NODE_SUBJECT_NODE && vlen == 1 && val[0] == IOTDATA_NODE_ACTION_NODE_REBOOT)
            reboot = true;
        if (key == IOTDATA_NODE_SUBJECT_MESH && vlen == 1 && val[0] == 0x7F)
            mine = true;
    }
    CHECK(!bad_shape, "every entry's SHAPE matches its key's RANGE: empty below 0x40, one action byte above");
    CHECK(!dup, "and each askable subject appears ONCE -- the old shape repeated one key ten times, which a JSON reader rendered as one member");
    /* TEN requestable types -- every one that carries something of its own, DISCRIMINATOR excluded
       because a modifier has no state to state, and REQUEST itself included because "what may I ask
       you" is as answerable as "what may I tell you". Nine until the split added the tenth. */
    CHECK(askables == 10, "ten askable subjects, one per reportable type");
    CHECK(status, "a request for STATUS is advertised, and covers the tables");
    CHECK(reboot, "the node's OWN verbs are here now, which is where they are sent");
    CHECK(mine, "and the device's own, at the subject it declared");
    CHECK(verbs == 3, "three verbs: REBOOT and RESET from the platform, and the device's one");
    CHECK(seen == askables + verbs, "and nothing else in the list");
    CHECK(rqlen == 20 + 3 * 3, "TWENTY bytes of askables -- two each, where the fixed key cost three -- and three per verb");

    /* --- CONTROL's report: the APPLICATION's keys, and nothing of the platform's --------------
       It was the verb inventory until 2026-12-06. What is left is a list of keys the application
       allocated in a space the platform does not touch -- so they are BARE, like an askable: an
       empty value is "you may send me this", and the platform cannot say more because it does not
       know what any of them take. */
    static const uint8_t appkeys[] = { 0x00u, 0x40u, 0xA3u };
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_control_encode(&kv, appkeys, 3u, NULL, 0) == 6, "three application keys, two bytes each");
    unsigned app_seen = 0;
    bool app_valued = false, app_0x40 = false;
    cur = 0;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen)) {
        app_seen++;
        if (vlen != 0)
            app_valued = true;
        if (key == 0x40u)
            app_0x40 = true;
    }
    CHECK(app_seen == 3 && !app_valued, "each a bare key: the key IS the command, so there is no action byte");
    /* AND 0x40 IS JUST A KEY HERE. In REQUEST that number is SUBJECT_NODE and carries verbs; in
       CONTROL the range rule does not apply at all, because the whole space is the application's.
       That is the difference the migration created, and it is worth pinning: an application is free
       to use 0x40 without colliding with anything. */
    CHECK(app_0x40, "0x40 is an ordinary application key in CONTROL -- the range rule is REQUEST's, not the protocol's everywhere");

    /* A NODE WITH NO APPLICATION COMMANDS answers emptily, which is an answer and the common case. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_control_encode(&kv, NULL, 0u, NULL, 0) == 0, "no application commands is an EMPTY report, not an error");

    /* a buffer too small must fail rather than advertise half a list -- a truncated report is a
       node claiming less than it can do, which is a worse lie than claiming more */
    uint8_t small[4];
    iotdata_kvr_init(&kv, small, sizeof(small));
    CHECK(iotdata_node_control_encode(&kv, appkeys, 3u, NULL, 0) == -1, "a short buffer is an error");
    iotdata_kvr_init(&kv, small, sizeof(small));
    CHECK(iotdata_node_request_encode(&kv, &meshy, NULL, 0) == -1, "for either report");

    /* --- AND NOW THE SELECTION MEANS SOMETHING (2026-11-27) -----------------------------------
       A SUBJECT LIST, honoured per subject rather than once for the whole report. This is the
       narrowing that the one-fixed-key shape could not express at all. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_request_encode(&kv, &meshy, (const uint8_t[]){ IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TLV_STATUS }, 2) == 4, "`requ version status` is TWO entries and nothing else");
    cur = 0;
    bool only_two = true;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen))
        if (key != IOTDATA_NODE_TLV_VERSION && key != IOTDATA_NODE_TLV_STATUS)
            only_two = false;
    CHECK(only_two, "and they are the two that were named");
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_request_encode(&kv, &meshy, (const uint8_t[]){ IOTDATA_NODE_TLV_VERSION }, 1) == 2, "one subject is one entry");

    /* A SELECTION CAN NARROW TO THE VERBS TOO, now that they are in the same report -- which is the
       question `ctrl mesh` used to be, asked of the type that answers it now. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_request_encode(&kv, &meshy, (const uint8_t[]){ IOTDATA_NODE_SUBJECT_MESH }, 1) > 0, "`requ mesh` is the mesh's verbs");
    cur = 0;
    bool mesh_only = true;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen))
        if (key != IOTDATA_NODE_SUBJECT_MESH)
            mesh_only = false;
    CHECK(mesh_only, "and NOT the node's, nor the askables -- which is the narrowing the fixed key could not express");
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_request_encode(&kv, &meshy, (const uint8_t[]){ IOTDATA_NODE_SUBJECT_NODE }, 1) == 6, "and `requ node` is the node's two verbs");

    /* AND CONTROL'S SELECTION NARROWS BY KEY, the same way. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_control_encode(&kv, appkeys, 3u, (const uint8_t[]){ 0xA3u }, 1) == 2, "one application key named is one entry");
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_control_encode(&kv, appkeys, 3u, (const uint8_t[]){ 0x7Eu }, 1) == 0, "and a key this application does not have is an EMPTY answer, not an error");

    /* A SUBJECT THE REPORT HAS NOTHING FOR IS AN EMPTY ANSWER, not a refusal: the question was
       understood. This is the seam's rule everywhere. VERSION bears no verbs and is not a
       subsystem, so asking REQUEST for it yields its askable entry and no verb -- which is why the
       old "`ctrl version` is empty" check moved to asserting a SHAPE above rather than a count. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_request_encode(&kv, &meshy, (const uint8_t[]){ 0x7F }, 1) == 0, "a subject number nothing has claimed is an empty answer");
    /* AND NODE IS NOT REPORTABLE, so it contributes no askable -- only its verbs, which is exactly
       what `requ node` returning 6 and not 8 above says. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_request_encode(&kv, NULL, (const uint8_t[]){ IOTDATA_NODE_SUBJECT_MESH }, 1) == 0, "and with no device report struct, `requ mesh` is empty: the platform has no mesh verbs of its own");
}

/* REQUEST'S OWN EDGES, added 2026-12-03. The group above proves the inventory's SHAPE and the
   selection's narrowing; these are the three questions it does not ask, plus the one that checks
   the inventory is telling the truth.
 *
 * WHY THE LAST ONE MATTERS MOST: an inventory is a PROMISE. `requ` says "these are the subjects you
 * may ask me for", and nothing anywhere asserted that asking one actually yields anything -- the
 * promise and the keeping of it are produced by different code. A subject advertised but
 * unbuildable is the worst shape in the protocol, because a manager has no way to tell it from a
 * lost frame: it asks, nothing comes back, and the node insisted it would answer. */
static void test_request_edges(void) {
    printf("\nREQUEST's edges: a NULL encoder, a repeated subject, order, and whether the inventory tells the truth\n");
    uint8_t buf[256];
    iotdata_kvr_t kv;
    size_t cur;
    uint8_t key, vlen;
    const uint8_t *val;

    /* A NULL ENCODER IS A REFUSAL, not a crash. The group above passes a NULL SELECTION, which is a
       legitimate caller meaning "everything"; the encoder itself is a different argument. */
    CHECK(iotdata_node_request_encode(NULL, NULL, NULL, 0) == -1, "a NULL encoder refuses");
    CHECK(iotdata_node_request_encode(NULL, NULL, (const uint8_t[]){ IOTDATA_NODE_TLV_VERSION }, 1) == -1, "and refuses with a selection too, rather than reading it first");

    /* A SUBJECT NAMED TWICE IS STILL ONE ENTRY. A selection is a SET, so `requ version version` and
       `requ version` are the same question -- and the inventory group already asserts no key
       repeats, which a duplicated selection must not be able to break. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    const int twice = iotdata_node_request_encode(&kv, NULL, (const uint8_t[]){ IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TLV_VERSION }, 2);
    CHECK(twice == 2, "a subject named twice is ONE entry: a selection is a set, not a multiset");
    unsigned n = 0;
    cur = 0;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen))
        n++;
    CHECK(n == 1, "so a reader never sees the same subject twice, whatever was asked");

    /* AND ORDER DOES NOT CHANGE THE ANSWER, which VERSION's key axis asserts and this one did not */
    uint8_t fwd[64], rev[64];
    iotdata_kvr_init(&kv, fwd, sizeof(fwd));
    const int lf = iotdata_node_request_encode(&kv, NULL, (const uint8_t[]){ IOTDATA_NODE_TLV_VERSION, IOTDATA_NODE_TLV_STATUS }, 2);
    const size_t lenf = kv.len;
    iotdata_kvr_init(&kv, rev, sizeof(rev));
    const int lr = iotdata_node_request_encode(&kv, NULL, (const uint8_t[]){ IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TLV_VERSION }, 2);
    CHECK(lf == lr && lf == 4, "two subjects are four bytes whichever order they were named in");
    CHECK(lenf == kv.len && memcmp(fwd, rev, lenf) == 0, "and the BYTES are identical: the report is in the node's order, not the asker's");

    /* THE INVENTORY TELLS THE TRUTH: every subject it advertises resolves to a name, and asking for
       that one subject alone comes back as exactly that one entry. The second half is the promise
       being kept -- advertised AND individually askable, which is what a manager walks. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_request_encode(&kv, NULL, NULL, 0) > 0, "the whole inventory encodes");
    /* THE ASKABLE HALF ONLY, because that is what this promise is about: a VERB is advertised here
       too since 2026-12-06, and "asked for alone it comes back as itself" is not a claim about a
       verb -- asking for subject NODE yields its verbs, not an askable entry. The platform's own
       REBOOT and RESET appear whatever report struct is passed, which is why filtering by range is
       the right filter and a count is not. */
    uint8_t subjects[16];
    uint8_t count = 0;
    cur = 0;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && count < (uint8_t)sizeof(subjects))
        if (iotdata_node_subject_has_selection(key))
            subjects[count++] = key;
    CHECK(count == 10, "ten advertised ASKABLE subjects, as the shape group counts them");
    unsigned named = 0, askable = 0;
    for (uint8_t i = 0; i < count; i++) {
        if (iotdata_node_tlv_name(subjects[i]) != NULL)
            named++;
        uint8_t one[8];
        iotdata_kvr_t k1;
        iotdata_kvr_init(&k1, one, sizeof(one));
        if (iotdata_node_request_encode(&k1, NULL, &subjects[i], 1) == 2 && k1.len >= 1 && one[0] == subjects[i])
            askable++;
    }
    CHECK(named == count, "every advertised subject has a NAME a manager can type -- an unnameable subject is unaskable in practice");
    CHECK(askable == count, "and every one of them, asked for ALONE, comes back as exactly itself: the inventory's promise, kept");
}

/* WHAT A QUALIFIED REQUEST PUTS ON THE AIR. `[ VERSION ][ SERIAL ]` is the shape iotdata_node.h
   has documented since the CONTROL keys were written, and until 2026-11-26 no medium could build
   it and no node could read it. The bytes are asserted literally because that sentence in the
   header is the specification: one key byte after the subject, in the order they were named, and
   NOTHING at all when nothing was named. */
static void test_version_request_bytes(void) {
    printf("a VERSION request is keyed by its SUBJECT and carries [key...], and nothing when no key was named\n");
    const iotdata_node_control_command_t *const c = iotdata_node_control_find("vers");
    CHECK(c != NULL && c->arg == IOTDATA_NODE_CONTROL_ARG_KEYS, "`vers` takes a key list");
    if (c == NULL)
        return;

    uint8_t buf[32];
    iotdata_kvr_t kv;
    iotdata_node_control_args_t a;
    char *v[8];
    size_t cur;
    uint8_t key, vlen;
    const uint8_t *val;

#define BUILD(argc_, ...) \
    do { \
        const char *const words[] = { __VA_ARGS__ }; \
        for (int k = 0; k < (argc_); k++) \
            v[k] = (char *)(uintptr_t)words[k]; \
        iotdata_kvr_init(&kv, buf, sizeof(buf)); \
        const iotdata_node_control_command_t *const cc = iotdata_node_control_from_argv((argc_), v, &a, NULL); \
        if (cc != NULL) \
            (void)iotdata_node_control_build(&kv, cc, &a); \
        cur = 0; \
    } while (0)

    BUILD(1, "vers");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VERSION && vlen == 0, "`vers` is the SUBJECT AS THE KEY and an EMPTY value -- two bytes where it used to be three");

    BUILD(2, "vers", "serial");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VERSION && vlen == 1 && val[0] == IOTDATA_NODE_VERSION_SERIAL,
          "`vers serial` is [VERSION][SERIAL], which is the sentence the header already contained -- now key then value");

    BUILD(3, "vers", "serial", "image");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VERSION && vlen == 2 && val[0] == IOTDATA_NODE_VERSION_SERIAL && val[1] == IOTDATA_NODE_VERSION_IMAGE,
          "and two keys are two bytes, in the order they were typed");

    /* A WORD THAT IS NOT A KEY DOES NOT PARSE, and says WHICH word. Dropping it would ask a
       narrower question that comes back answered in full confidence -- the same failure a
       truncated content selection would be, one layer up. */
    BUILD(2, "vers", "mesh");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "`vers mesh` does not parse: `mesh` is another subject's word");
    CHECK(strcmp(a.keys_unknown, "mesh") == 0, "and the word itself comes back, because `one of your keys is wrong` answers nothing");
    BUILD(2, "vers", "3");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "nor does a bare key NUMBER -- these are names, so `vers 3` is not the serial by accident");

    /* TOO MANY IS REFUSED, NOT TRUNCATED, for the reason the contents bound gives. */
    {
        char *many[2 + IOTDATA_NODE_CONTROL_KEYS_MAX + 1];
        iotdata_node_control_args_t ma;
        many[0] = (char *)(uintptr_t)"vers";
        for (int k = 1; k <= (int)IOTDATA_NODE_CONTROL_KEYS_MAX + 1; k++)
            many[k] = (char *)(uintptr_t)"serial";
        CHECK(iotdata_node_control_from_argv(1 + (int)IOTDATA_NODE_CONTROL_KEYS_MAX, many, &ma, NULL) != NULL && ma.keys_count == IOTDATA_NODE_CONTROL_KEYS_MAX, "as many keys as the struct holds parse");
        CHECK(iotdata_node_control_from_argv(2 + (int)IOTDATA_NODE_CONTROL_KEYS_MAX, many, &ma, NULL) == NULL && ma.keys_overflow, "and one more does not parse at all");
    }

    /* THE OTHER SUBJECT THAT TAKES ONE, whose builder has read a key list since it was written. */
    BUILD(2, "sett", "station");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_SETTINGS && vlen == 1 && val[0] == IOTDATA_NODE_SETTINGS_STATION, "`sett station` asks for the station id without the schedule behind it");

    /* STATUS IS THE ONE WITH BOTH, so its request is `[scope][key]*' and the SCOPE BYTE GOES
       WHENEVER A KEY FOLLOWS -- even a zero one -- because a key's meaning is its position. */
    BUILD(1, "stat");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_STATUS && vlen == 0, "`stat` alone is the subject by itself, which is now the key by itself");
    BUILD(2, "stat", "mesh");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_STATUS && vlen == 1 && val[0] == IOTDATA_NODE_STATUS_SCOPE_MESH, "`stat mesh` is the scope alone, and the scope is now the whole value");
    BUILD(3, "stat", "mesh", "mesh-cost");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_STATUS && vlen == 2 && val[0] == IOTDATA_NODE_STATUS_SCOPE_MESH && val[1] == IOTDATA_NODE_STATUS_MESH_COST,
          "`stat mesh mesh-cost` is the scope then the key, under the subject");
    BUILD(2, "stat", "uptime-s");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "a key with NO scope in front of it does not parse: the wire puts the scope first and there is nowhere else to read it");
    BUILD(3, "stat", "mesh", "serial");
    CHECK(iotdata_node_control_from_argv(3, v, &a, NULL) == NULL && strcmp(a.keys_unknown, "serial") == 0, "and another subject's key is refused by name, as everywhere else");

    /* CONFIG'S UNIT IS A KEY LIKE EVERYBODY ELSE'S NOW (2026-12-06): its rows are a plain kvr,
       [key][vlen][type][value], so a selection is `[scope][id:u8]*` -- the same shape as STATUS's
       `[scope][key]*`. It was a list of TWELVE-BIT ids in two bytes each, which is what
       iotdata_node_select_has_id16() existed for and why a rule's key window could not name a row. */
    BUILD(1, "conf");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_CONFIG && vlen == 0, "`conf` alone is the subject by itself");
    BUILD(2, "conf", "written");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_CONFIG && vlen == 1 && val[0] == IOTDATA_NODE_CONFIG_SCOPE_WRITTEN, "`conf written` is the scope alone");
    BUILD(3, "conf", "all", "0x4A");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_CONFIG && vlen == 2 && val[0] == IOTDATA_NODE_CONFIG_SCOPE_ALL && val[1] == 0x4Au,
          "`conf all 0x4A` carries the scope and then ONE BYTE of id -- and the zero scope goes, because an id's meaning is its position");
    BUILD(4, "conf", "all", "0x4A", "75");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_CONFIG && vlen == 3 && val[2] == 0x4Bu, "and a second row, typed in decimal, because an id is an id either way");
    BUILD(3, "conf", "all", "0x100");
    CHECK(iotdata_node_control_from_argv(3, v, &a, NULL) == NULL, "an id past the eight-bit key space does not parse: refused, not clamped");
    BUILD(3, "conf", "all", "sample-interval");
    CHECK(iotdata_node_control_from_argv(3, v, &a, NULL) == NULL, "nor does a row NAME -- those live in the application's table, which this layer cannot see");
    BUILD(2, "conf", "0x104");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "and an id with no scope in front of it does not parse, as for STATUS");

    /* THE INVENTORY'S TWO HALVES, OVER THE WIRE -- which since the split are two WORDS asking two
       SUBJECTS, not two keys of one. `requ` is what you may ask, `ctrl` what you may tell. */
    BUILD(1, "requ");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_REQUEST && vlen == 0, "`requ` asks for what this node can be ASKED for");
    BUILD(1, "ctrl");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_CONTROL && vlen == 0, "and `ctrl` for what it can be TOLD to do");

    /* AND THE NARROWING REQUEST COULD NOT TAKE BEFORE (2026-11-27). Its key is a SUBJECT, so its
       selection is a list of subject NAMES -- which is a question an operator actually has.
       `ctrl mesh` IS NOW REFUSED BY NAME, and that is the migration's point arriving at the console:
       MESH is a platform subsystem, its verbs travel as REQUEST, and CONTROL's keys are the
       APPLICATION's. So the word does not resolve -- and must not, because 0x41 in CONTROL is an
       ordinary application key and silently sending one there would be a word meant for the platform
       delivered to the device as something else entirely. */
    BUILD(2, "ctrl", "mesh");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL && strcmp(a.keys_unknown, "mesh") == 0, "`ctrl mesh` is refused BY NAME: a subsystem's verbs are REQUEST's, not an application key");
    BUILD(2, "requ", "mesh");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_REQUEST && vlen == 1 && val[0] == IOTDATA_NODE_SUBJECT_MESH, "while `requ mesh` asks what may be told to the MESH, and nothing else");
    BUILD(3, "requ", "version", "status");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_REQUEST && vlen == 2 && val[0] == IOTDATA_NODE_TLV_VERSION && val[1] == IOTDATA_NODE_TLV_STATUS,
          "and `requ version status` names two of them, in the order typed");
    BUILD(2, "requ", "nonesuch");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL && strcmp(a.keys_unknown, "nonesuch") == 0, "a word that is no subject is refused BY NAME, the same rule as `vers mesh`");

    /* THE WORD THAT PICKED A HALF, AND WHAT BECAME OF IT -- recorded because it reversed three times
       in ten days, which is the most any one word here has moved:
         until 2026-11-27  `ctrl request` picked the request HALF of one inventory;
         then              refused by name, `request` being REQUEST's key and not CONTROL's;
         then 2026-11-27   parsed again, every subject being a key of BOTH inventories;
         now  2026-12-06   refused again, and for the reason that will last: CONTROL has no subjects
                           at all, so there is no reading under which a subject word belongs to it.
       Three of those four states are reachable spellings of "ask the wrong type", which is why this
       sits in the suite rather than in a comment. The question an operator wants is `requ`. */
    BUILD(2, "ctrl", "request");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL && strcmp(a.keys_unknown, "request") == 0, "`ctrl request` is refused by name: CONTROL has no subjects to narrow by");
    BUILD(2, "requ", "control");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_REQUEST && vlen == 1 && val[0] == IOTDATA_NODE_TLV_CONTROL,
          "while `requ control` is a question with a real answer: CONTROL is one of the subjects you may ask about");

    /* VARIANT, KEYED BY FLAVOUR AND VARIANT (2026-12-03): a key is [flavour:3][variant:4], so a
       FLAVOUR WORD resolves to that flavour's WILDCARD -- index 15, "every variant" -- and not to
       variant 0. That distinction is the whole reason the keydef rows are keyed at flavour|ALL: had
       they been keyed at the flavour base, `vari labels` would have resolved to 0x10 and quietly
       asked about one variant out of nine, which is a wrong answer rather than an error.
       The words changed with the keys: `names` became `labels` (one per slot, the variant's own
       name having moved to a key of its own) and `variant` became `fields` -- which also settles
       the complaint this block used to carry, that `vari variant` was the one phrase in the
       vocabulary that did not read like what it meant. */
    BUILD(2, "vari", "labels");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VARIANT && vlen == 1 && val[0] == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_LABELS, IOTDATA_NODE_VARIANT_INDEX_ALL),
          "`vari labels` asks for 0x1F: the LABELS flavour of EVERY variant, not of variant 0");
    BUILD(2, "vari", "fields");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VARIANT && vlen == 1 && val[0] == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, IOTDATA_NODE_VARIANT_INDEX_ALL),
          "and `vari fields` for 0x0F, the ids of every variant -- the cheap half, now sayable");
    BUILD(2, "vari", "name");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VARIANT && vlen == 1 && val[0] == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, IOTDATA_NODE_VARIANT_INDEX_ALL),
          "and `vari name` for 0x2F -- the cheapest useful question, which LABELS used to make expensive");
    BUILD(1, "vari");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VARIANT && vlen == 0, "while an unqualified `vari` names no key at all -- which now means EVERYTHING, like every other subject");
    /* THE RETIRED WORDS MUST NOT RESOLVE. A vocabulary change that leaves the old word working is
       the worst outcome: `vari names` would have kept parsing and asked for a key that means
       something else now. It is refused, by the same path any other subject's word is. */
    BUILD(2, "vari", "names");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "the retired `names` is refused rather than resolving to something else");
    BUILD(2, "vari", "variant");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "and so is the retired `variant`");
    /* AND A WORD MAY NAME ONE VARIANT, which is the half of this split that an operator can
       actually type: `labels:3`. Without it "ask about one variant" was sayable only by composing
       raw key bytes, which is not something a console or a manager tool does. */
    BUILD(2, "vari", "labels:3");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VARIANT && vlen == 1 && val[0] == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_LABELS, 3),
          "`vari labels:3` is 0x13 -- one flavour of one variant");
    BUILD(2, "vari", "fields:0");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VARIANT && vlen == 1 && val[0] == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 0),
          "and variant 0 is sayable as 0, not confused with the bare word");
    BUILD(2, "vari", "fields:14");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_TLV_VARIANT && vlen == 1 && val[0] == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 14), "up to 14, the last real variant");
    /* THE REFUSALS, each for its own reason and each naming the word rather than guessing */
    BUILD(2, "vari", "fields:15");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "15 is refused: it IS the wildcard, which the bare word already says -- one spelling per thing");
    BUILD(2, "vari", "fields:23");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "and 23 is refused rather than masked down to variant 7");
    BUILD(2, "vari", "fields:");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "a colon with nothing after it is not a question");
    BUILD(2, "vari", "fields:x");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "nor is one with a non-digit after it");
    BUILD(2, "vari", "serial");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "and another subject's word is still refused: `serial` is VERSION's, not VARIANT's");
#undef BUILD
}

/* --- THE LINE BETWEEN THE PLATFORM'S KEYS AND THE APPLICATION'S (I.6, 2026-12-08) -------------
 *
 * TWO CLAIMS, AND A GUARD FOR EACH IS ONLY WORTH ITS LINES IF IT FIRES. The registration seam
 * asserts, so the refusal is a SIGABRT and cannot be observed in-process -- hence the fork. That is
 * a new shape for this file, and it is here rather than in a comment because a guard nobody tests
 * is the thing I.10 is about: delete either assert and these two cases are the only thing that
 * notices.
 *
 * WHY ASSERT AND NOT RETURN: a command table is a compile-time constant in every caller, so a bad
 * entry is wrong on the first boot and every boot after. A node that quietly dropped the row would
 * be a node whose console is missing a verb for reasons nobody can see. */
static int registers_without_dying(const iotdata_node_control_command_t *const tbl, const uint8_t count) {
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        /* THE CHILD'S OUTPUT IS DISCARDED, so an expected abort does not print an assertion
           failure into the middle of a passing run and read as a fault. */
        FILE *const nul = fopen("/dev/null", "we");
        if (nul != NULL) {
            (void)dup2(fileno(nul), STDERR_FILENO);
            (void)dup2(fileno(nul), STDOUT_FILENO);
        }
        iotdata_node_control_init(tbl, count);
        _exit(0);
    }
    if (pid < 0)
        return -1; /* cannot fork: reported by the caller as a failure, never as a pass */
    int status = 0;
    (void)waitpid(pid, &status, 0);
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 1 : 0;
}

static void test_key_ownership(void) {
    printf("\n-- the platform's CONTROL keys and the application's own\n");

    /* THE INSTRUMENT FIRST, against known inputs (friction P.11). A membership test that answered
       `true` for everything would make every case below pass for the wrong reason. */
    CHECK(iotdata_node_control_key_is_platform(IOTDATA_NODE_CONTROL_KEY_MEASURE), "0x00 is a key the platform allocated");
    CHECK(iotdata_node_control_key_is_platform(IOTDATA_NODE_CONTROL_KEY_CART), "and so is 0x01");
    CHECK(!iotdata_node_control_key_is_platform(0x05), "0x05 is nobody's: the platform never handed it out");
    CHECK(!iotdata_node_control_key_is_platform(0x80), "and 0x80 is the application's band, not the platform's");

    static const iotdata_node_control_command_t legal[] = {
        { "measure", _APP(IOTDATA_NODE_CONTROL_KEY_MEASURE), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
        { "mine", _APP(0x80), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    };
    CHECK(registers_without_dying(legal, 2) == 1, "a platform key and an app key at 0x80 register side by side");

    /* NO-MAN'S LAND: not allocated by the platform, not in the application's band. It reads as a
       platform feature to every operator and every tool, and the day the platform allocates 0x05
       the two verbs answer for each other. */
    static const iotdata_node_control_command_t squat[] = {
        { "squat", _APP(0x05), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    };
    CHECK(registers_without_dying(squat, 1) == 0, "a CONTROL key the platform never allocated is REFUSED, not accepted quietly");

    /* THE CART'S OLD HOME, exactly as it was until this morning: an application's verb wearing a
       system action number under a subsystem, declared in the protocol header beside the recorder's
       own three. Nothing refused it, and the gateway -- which has no cart -- carried a wire
       encoding for it. */
    static const iotdata_node_control_command_t sys_action[] = {
        { "cart-enable", IOTDATA_NODE_TLV_REQUEST, IOTDATA_NODE_SUBJECT_RECORDER, 0x03, IOTDATA_NODE_CONTROL_ARG_FIXED, 1 },
    };
    CHECK(registers_without_dying(sys_action, 1) == 0, "and an app verb at a SYSTEM action under a subsystem is REFUSED (this is I.6's shape)");

    /* PUT THE REAL TABLE BACK: the fork cases cannot have disturbed it (the child dies), but the
       legal case above registered its own, and every later test reads the app table. */
    iotdata_node_control_init(NULL, 0);
}

int main(void) {
    printf("iotdata_node_control: one node, driven two ways\n\n");
    test_vocabulary();
    test_results();
    test_app_commands();
    test_console();
    test_every_command_builds();
    test_media_agree();
    test_content_request_bytes();
    test_version_request_bytes();
    test_report();
    test_request_edges();
    test_key_ownership();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
