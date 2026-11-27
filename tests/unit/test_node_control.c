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

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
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

    /* every row must name a key the key table knows, or a manager cannot decode what it built */
    for (uint8_t i = 0;; i++) {
        const iotdata_node_control_command_t *const c = iotdata_node_control_at(i);
        if (c == NULL)
            break;
        if (c->arg == IOTDATA_NODE_CONTROL_ARG_REPORTS)
            continue; /* not one key */
        if (iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_CONTROL, c->key) == NULL) {
            printf("  FAIL: %s emits key 0x%02X, which is not in the key table\n", c->name, c->key);
            fails++;
        }
    }
}

static void test_app_commands(void) {
    printf("a device adds its own, and cannot take a word that is taken\n");
    static const iotdata_node_control_command_t app[] = {
        /* a TSA's own, on a proprietary SUBJECT -- which the old derived scheme could not reach */
        { "calibrate", IOTDATA_NODE_CONTROL_CONTROL, 0x80, 0x10, IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
        { "boot", IOTDATA_NODE_CONTROL_CONTROL, 0x80, 0x11, IOTDATA_NODE_CONTROL_ARG_NONE, 0 }, /* redefining a built-in */
    };
    iotdata_node_control_init(app, (uint8_t)(sizeof(app) / sizeof(app[0])));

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

    c = argv_find(&a, &used, 5, "node", "filters", "update", "0xABC", "block");
    CHECK(c != NULL && a.action == IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK, "`block` is an action");
    c = argv_find(&a, &used, 3, "node", "filters", "clear");
    CHECK(c != NULL && a.scope_filter == IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_ALL, "no scope word = every entry");
    c = argv_find(&a, &used, 4, "node", "filters", "clear", "manual");
    CHECK(c != NULL && a.scope_filter == IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_MANUAL, "and a scope word is read");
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
    CHECK(argv_find(&a, &used, 4, "node", "filters", "update", "57d") == NULL, "a bare hex station is refused, not read as 57");
    c = argv_find(&a, &used, 4, "node", "filters", "update", "0x57d");
    CHECK(c != NULL && a.station == 0x57Du, "with the 0x it is the station it looks like");
    c = argv_find(&a, &used, 4, "node", "filters", "update", "1405");
    CHECK(c != NULL && a.station == 0x57Du, "and decimal still means decimal: the same node");
    /* and a leading zero is not octal: `057` was station 47 under strtol's base 0 */
    c = argv_find(&a, &used, 4, "node", "filters", "update", "057");
    CHECK(c != NULL && a.station == 57u, "a leading zero is decimal, not octal");
    CHECK(argv_find(&a, &used, 4, "node", "filters", "update", "12abc") == NULL, "and trailing rubbish is refused rather than ignored");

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
        { "{\"cmd\":\"node-filters-update\",\"station\":\"0xABC\",\"action\":\"block\"}", 5, { "node", "filters", "update", "0xABC", "block" } },
        { "{\"cmd\":\"node-filters-clear\",\"scope\":\"manual\"}", 4, { "node", "filters", "clear", "manual" } },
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
        { IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0u, { 0u }, 1u, { IOTDATA_NODE_TLV_CONTENT }, "no scope, no id: the subject alone, which the seam reads as everything" },
        { IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, 0u, { 0u }, 2u, { IOTDATA_NODE_TLV_CONTENT, IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS }, "a scope and no id" },
        { IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 1u, { 0x1a2b3cu }, 5u, { IOTDATA_NODE_TLV_CONTENT, 0x00u, 0x1au, 0x2bu, 0x3cu }, "AND THE ZERO SCOPE GOES, because the id's meaning is its position" },
        { IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, 1u, { 0x1a2b3cu }, 5u, { IOTDATA_NODE_TLV_CONTENT, 0x01u, 0x1au, 0x2bu, 0x3cu }, "one manifest, by id" },
        /* A SET IS THE SAME BYTES, REPEATED, with no count and no separator: the length says how
           many, which is the one arithmetic that cannot disagree with the payload. */
        { IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 2u, { 0x1a2b3cu, 0x4d5e6fu }, 8u, { IOTDATA_NODE_TLV_CONTENT, 0x00u, 0x1au, 0x2bu, 0x3cu, 0x4du, 0x5eu, 0x6fu }, "two ids, back to back, in the order given" },
        { IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, 3u, { 0x1a2b3cu, 0x4d5e6fu, 0x001005u }, 11u, { IOTDATA_NODE_TLV_CONTENT, 0x01u, 0x1au, 0x2bu, 0x3cu, 0x4du, 0x5eu, 0x6fu, 0x00u, 0x10u, 0x05u }, "and three in the other scope" },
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
        CHECK(key == IOTDATA_NODE_CONTROL_REQUEST, "and it is a REQUEST, not a command: a read is not a verb");
        CHECK(vlen == cases[i].vlen && val != NULL && memcmp(val, cases[i].want, vlen) == 0, cases[i].why);
    }
}

static void test_report(void) {
    printf("the report: what a node says it accepts\n");
    static const uint8_t own[] = { IOTDATA_NODE_SUBJECT_MESH, 0x7F }; /* one (subject, action) pair */
    uint8_t buf[128];
    iotdata_kvr_t kv;

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    const iotdata_node_control_report_t plain = { .actions = NULL, .actions_count = 0 };
    CHECK(iotdata_node_control_encode(&kv, &plain, NULL, 0) > 0, "packed");
    /* the seven every node answers */
    uint8_t seen = 0;
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen))
        seen++;
    /* nine requestable types -- every one that carries something of its own, DISCRIMINATOR
       excluded because a modifier has no state to state -- plus reboot and reset */
    CHECK(seen == 11, "nine requests, plus the node's two actions");

    /* The tables have no request keys of their own any more: asking for one is STATUS_REQUEST
       with a scope bit, so the inventory must carry STATUS_REQUEST and nothing table-shaped. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    const iotdata_node_control_report_t meshy = { .actions = own, .actions_count = (uint8_t)(sizeof(own) / 2u) };
    CHECK(iotdata_node_control_encode(&kv, &meshy, NULL, 0) > 0, "packed");
    bool status = false, mine = false, reboot = false;
    cur = 0;
    while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen)) {
        if (key == IOTDATA_NODE_CONTROL_REQUEST && vlen == 1 && val[0] == IOTDATA_NODE_TLV_STATUS)
            status = true;
        if (key == IOTDATA_NODE_CONTROL_CONTROL && vlen == 2 && val[0] == IOTDATA_NODE_SUBJECT_NODE && val[1] == IOTDATA_NODE_ACTION_NODE_REBOOT)
            reboot = true;
        if (key == IOTDATA_NODE_CONTROL_CONTROL && vlen == 2 && val[0] == IOTDATA_NODE_SUBJECT_MESH)
            mine = true;
    }
    CHECK(status, "a request for STATUS is advertised, and covers the tables");
    CHECK(reboot, "and the node's own actions");
    CHECK(mine, "and the device's own");

    /* a buffer too small must fail rather than advertise half a list -- a truncated report is a
       node claiming less than it can do, which is a worse lie than claiming more */
    uint8_t small[4];
    iotdata_kvr_init(&kv, small, sizeof(small));
    CHECK(iotdata_node_control_encode(&kv, &meshy, NULL, 0) == -1, "a short buffer is an error");

    /* AND THE INVENTORY NARROWS BY KEY, because it has two halves gathered from different places:
       REQUEST is what you may ASK this node for, CONTROL is what you may TELL it to do. TABLE 2b
       used to say an inventory has no parts; it has exactly two. */
    for (int half = 0; half < 2; half++) {
        const uint8_t want = half ? (uint8_t)IOTDATA_NODE_CONTROL_CONTROL : (uint8_t)IOTDATA_NODE_CONTROL_REQUEST;
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        CHECK(iotdata_node_control_encode(&kv, &meshy, &want, 1) > 0, half ? "the verbs alone pack" : "the askables alone pack");
        uint8_t other = 0, ours = 0;
        cur = 0;
        while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen))
            (key == want) ? ours++ : other++;
        CHECK(ours > 0 && other == 0, half ? "and carry CONTROL entries and nothing else" : "and carry REQUEST entries and nothing else");
    }
    /* A KEY THIS SUBJECT HAS NOTHING FOR IS AN EMPTY ANSWER, not a refusal: the question was
       understood. (0x02 is not a CONTROL key; it is in the same reserved space every subject has.) */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_control_encode(&kv, &meshy, (const uint8_t[]){ 0x02 }, 1) == 0, "a key the inventory has nothing for gives an empty report, not an error");
}

/* WHAT A QUALIFIED REQUEST PUTS ON THE AIR. `[ VERSION ][ SERIAL ]` is the shape iotdata_node.h
   has documented since the CONTROL keys were written, and until 2026-11-26 no medium could build
   it and no node could read it. The bytes are asserted literally because that sentence in the
   header is the specification: one key byte after the subject, in the order they were named, and
   NOTHING at all when nothing was named. */
static void test_version_request_bytes(void) {
    printf("a VERSION request carries [subject][key...], and nothing when no key was named\n");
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
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_CONTROL_REQUEST && vlen == 1 && val[0] == IOTDATA_NODE_TLV_VERSION,
          "`vers` is the subject alone -- byte for byte the request it was before keys existed");

    BUILD(2, "vers", "serial");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_VERSION && val[1] == IOTDATA_NODE_VERSION_SERIAL,
          "`vers serial` is [VERSION][SERIAL], which is the sentence the header already contained");

    BUILD(3, "vers", "serial", "image");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 3 && val[1] == IOTDATA_NODE_VERSION_SERIAL && val[2] == IOTDATA_NODE_VERSION_IMAGE, "and two keys are two bytes, in the order they were typed");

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
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_SETTINGS && val[1] == IOTDATA_NODE_SETTINGS_STATION, "`sett station` asks for the station id without the schedule behind it");

    /* STATUS IS THE ONE WITH BOTH, so its request is `[scope][key]*' and the SCOPE BYTE GOES
       WHENEVER A KEY FOLLOWS -- even a zero one -- because a key's meaning is its position. */
    BUILD(1, "stat");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 1 && val[0] == IOTDATA_NODE_TLV_STATUS, "`stat` alone is the subject by itself, as it always was");
    BUILD(2, "stat", "mesh");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_STATUS && val[1] == IOTDATA_NODE_STATUS_SCOPE_MESH,
          "`stat mesh` is the scope alone -- byte for byte what it sent before keys existed");
    BUILD(3, "stat", "mesh", "mesh-cost");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 3 && val[0] == IOTDATA_NODE_TLV_STATUS && val[1] == IOTDATA_NODE_STATUS_SCOPE_MESH && val[2] == IOTDATA_NODE_STATUS_MESH_COST,
          "`stat mesh mesh-cost` is subject, scope, then the key");
    BUILD(2, "stat", "uptime-s");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "a key with NO scope in front of it does not parse: the wire puts the scope first and there is nowhere else to read it");
    BUILD(3, "stat", "mesh", "serial");
    CHECK(iotdata_node_control_from_argv(3, v, &a, NULL) == NULL && strcmp(a.keys_unknown, "serial") == 0, "and another subject's key is refused by name, as everywhere else");

    /* CONFIG IS THE SUBJECT WHOSE UNIT IS NOT A KEY: its rows are [id:12][type:4][value], so a
       selection is a list of TWELVE-BIT IDS in two bytes each. `[scope][id:u16]*`. */
    BUILD(1, "conf");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 1 && val[0] == IOTDATA_NODE_TLV_CONFIG, "`conf` alone is the subject by itself, as it always was");
    BUILD(2, "conf", "written");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_CONFIG && val[1] == IOTDATA_NODE_CONFIG_SCOPE_WRITTEN, "`conf written` is the scope alone");
    BUILD(3, "conf", "all", "0x104");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 4 && val[0] == IOTDATA_NODE_TLV_CONFIG && val[1] == IOTDATA_NODE_CONFIG_SCOPE_ALL && val[2] == 0x01u && val[3] == 0x04u,
          "`conf all 0x104` carries the scope and then the id BIG-ENDIAN -- and the zero scope goes, because an id's meaning is its position");
    BUILD(4, "conf", "all", "0x104", "261");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 6 && val[4] == 0x01u && val[5] == 0x05u, "and a second row, typed in decimal, because an id is an id either way");
    BUILD(3, "conf", "all", "0x1000");
    CHECK(iotdata_node_control_from_argv(3, v, &a, NULL) == NULL, "an id past the twelve-bit space does not parse: refused, not clamped");
    BUILD(3, "conf", "all", "sample-interval");
    CHECK(iotdata_node_control_from_argv(3, v, &a, NULL) == NULL, "nor does a row NAME -- those live in the application's table, which this layer cannot see");
    BUILD(2, "conf", "0x104");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "and an id with no scope in front of it does not parse, as for STATUS");

    /* THE INVENTORY'S TWO HALVES, over the wire. */
    BUILD(2, "ctrl", "request");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_CONTROL && val[1] == IOTDATA_NODE_CONTROL_REQUEST, "`ctrl request` asks for what this node can be ASKED for");
    BUILD(2, "ctrl", "control");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_CONTROL && val[1] == IOTDATA_NODE_CONTROL_CONTROL, "and `ctrl control` for what it can be TOLD to do");

    /* VARIANT, NORMALISED: its builder reads a key LIST now, so the word travels as the KEY and not
       as the WANT mask it used to be read as. `[VARIANT][0x01]` was WANT_ENTRY and answered with
       the wrong one of the two; it is NAMES, and this is the assertion that says so. */
    BUILD(2, "vari", "names");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_VARIANT && val[1] == IOTDATA_NODE_VARIANT_NAMES, "`vari names` asks for the NAMES key, which is byte 0x01 and not the mask 0x02");
    /* AND THE ENTRY KEY IS SPELT `variant', not `entry' -- its keydef says so, and the keydef is the
       only vocabulary. Worth a second look: the CONSTANT is ..._VARIANT_ENTRY and every doc table in
       iotdata_node.h calls it ENTRY, so `vari variant` is the one word in here that does not read
       like what it means. Renaming the keydef is a one-word change to a user-facing string, so it is
       not made in passing. */
    BUILD(2, "vari", "variant");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 2 && val[0] == IOTDATA_NODE_TLV_VARIANT && val[1] == IOTDATA_NODE_VARIANT_ENTRY,
          "and `vari variant` the ENTRY key, which is byte 0x00 -- unsayable while 0 meant a mask of nothing");
    BUILD(1, "vari");
    CHECK(iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen) && vlen == 1 && val[0] == IOTDATA_NODE_TLV_VARIANT, "while an unqualified `vari` names no key at all -- which VARIANT alone reads as ENTRY, not as everything");
    BUILD(2, "vari", "serial");
    CHECK(iotdata_node_control_from_argv(2, v, &a, NULL) == NULL, "and another subject's word is still refused: `serial` is VERSION's, not VARIANT's");
#undef BUILD
}

int main(void) {
    printf("iotdata_node_control: one node, driven two ways\n\n");
    test_vocabulary();
    test_app_commands();
    test_console();
    test_every_command_builds();
    test_media_agree();
    test_content_request_bytes();
    test_version_request_bytes();
    test_report();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
