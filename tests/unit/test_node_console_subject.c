//
// test_node_console_subject.c - ONE CONSOLE VERB PER NODE TLV, and the rendering it does.
//
// WHY THIS SUITE EXISTS. The six subject verbs (`recv`, `vari`, `ctrl`, `diag`, `cont`, `requ`) were
// added 2026-12-03 so every node TLV can be READ over the wire and not only over the air -- which
// matters most on a duty-cycled sensor, where an air read needs a held frame, an open window, and a
// retry the down table refuses for a day (doc/node.md finding 19).
//
// GROUP 1 IS THE ONE THAT EARNS ITS KEEP: it is a DRIFT GUARD, not a behaviour test. Matt's ask was
// *"we need to guarantee all commands ... matching all of the node tlvs"*, and a guarantee that
// lives in a comment is the thing this repository has been bitten by twice today. So the test
// enumerates the protocol's own subject list and fails if any subject has no console door. Add a
// TLV subject and this suite breaks until somebody gives it a verb.
//
// AND GROUP 4 IS A REGRESSION TEST FOR A BUG THE HARDWARE FOUND, NOT THE HOST. The console's emit
// prepends a `C (<ms>) ` tag to EVERY call, so the first version of the renderer -- which emitted
// one byte at a time -- turned a 140-byte VARIANT report into a hundred lines of
// `C (851) 00C (851) 08...`. Nothing on the host noticed, because a host test that captures text
// does not care how many calls produced it. So this one COUNTS THE CALLS.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
#include "device/d_platform_linux.h"
#include "device/d_common.h"
#include "device/d_format.h"
#include "device/d_console_linux.h"
#include "iotdata_node_utils.h"
#include "iotdata_node_version.h"
#include "iotdata_node_firmware.h"
#include "iotdata_node_console.h"
#include "iotdata_node_console_subject.h"

static int fails = 0;
#define CHECK(c, m)                                   \
    do {                                              \
        if (!(c)) {                                   \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++;                                  \
        } else                                        \
            printf("  ok: %s\n", m);                  \
    } while (0)

// --- the capture: what the renderer emitted, and IN HOW MANY CALLS -------------------------------
// The call count is an assertion of its own, not bookkeeping: see the note at the top.

#define CAP_MAX 8192
static char cap_buf[CAP_MAX];
static size_t cap_len = 0;
static unsigned cap_calls = 0;

static void cap_reset(void) {
    cap_buf[0] = '\0';
    cap_len = 0;
    cap_calls = 0;
}

__attribute__((format(printf, 1, 2))) static void cap_emit(const char *const fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int r = vsnprintf(cap_buf + cap_len, sizeof(cap_buf) - cap_len, fmt, ap);
    va_end(ap);
    if (r > 0)
        cap_len += (size_t)r;
    if (cap_len >= sizeof(cap_buf))
        cap_len = sizeof(cap_buf) - 1u;
    cap_calls++;
}

static bool cap_has(const char *const needle) { return strstr(cap_buf, needle) != NULL; }

/* ONE ARGV, built the way the console builds one: argv[0] IS THE VERB, which is how the handler
   knows which subject it was asked for. A test that passed the subject some other way would be
   testing a function this console never calls. */
static void run_verb(const char *const verb) {
    char v[16];
    snprintf(v, sizeof(v), "%s", verb);
    char *argv[1] = { v };
    cap_reset();
    iotdata_node_subject_console(cap_emit, 1000u, 1, argv);
}

// --- the builder under the handler, scripted per test --------------------------------------------

static uint8_t script[IOTDATA_NODE_CONSOLE_SUBJECT_BYTES];
static int script_len = 0;
static uint8_t script_saw_subject = 0xFF;

static int script_build(const uint8_t subject, uint8_t *const buf, const size_t size) {
    script_saw_subject = subject;
    if (script_len < 0)
        return script_len; /* a refusal, which is a different answer from an empty report */
    const size_t n = (size_t)script_len < size ? (size_t)script_len : size;
    memcpy(buf, script, n);
    return (int)n;
}

static void script_set(const uint8_t *const kv, const int len) {
    if (len > 0)
        memcpy(script, kv, (size_t)len);
    script_len = len;
    script_saw_subject = 0xFF;
}

// --- 1: EVERY NODE TLV HAS A CONSOLE DOOR (the drift guard) --------------------------------------

static void test_every_subject_has_a_door(void) {
    printf("1. every node TLV has a console door\n");

    /* THE FOUR WITH A RICHER HANDLER OF THEIR OWN, named here deliberately rather than skipped by a
       rule. `vers` and `stat` are platform built-ins; `sett` and `conf` have their own modules
       because they WRITE, and a write needs its own grammar and its own refusals. Naming them means
       a future change that removed one would have to come through this list. */
    static const uint8_t elsewhere[] = {
        IOTDATA_NODE_TLV_VERSION,  /* `vers`, iotdata_node_console.h */
        IOTDATA_NODE_TLV_STATUS,   /* `stat`, iotdata_node_console.h */
        IOTDATA_NODE_TLV_SETTINGS, /* `sett`, iotdata_node_console_settings.h */
        IOTDATA_NODE_TLV_CONFIG,   /* `conf`, iotdata_node_console_config.h */
    };

    /* REPORTABLE IS THE RIGHT FILTER, and the guard found that out by failing. Its first version
       required a door for every NAMED subject and flagged `discriminator` (0x08) -- correctly, by
       its own rule, and wrongly as a conclusion: DISCRIMINATOR is opaque bytes whose job is to
       change a frame's hash, so there is nothing to show and no verb should exist. The principled
       line is the protocol's own: a subject nothing can REPORT has nothing a console could read,
       and iotdata_node_tlv_is_reportable() is where that is already written down -- the same
       predicate iotdata_node_console_report.h refuses `report mesh` with. */
    unsigned covered = 0, named = 0, excluded = 0;
    for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT; t++) {
        const char *const nm = iotdata_node_subject_name(t);
        if (!nm)
            continue; /* not a subject: a type nothing addresses by word */
        if (!iotdata_node_tlv_is_reportable(t)) {
            excluded++;
            continue;
        }
        named++;
        bool has = false;
        for (size_t i = 0; i < sizeof iotdata_node_subject_console_verbs / sizeof iotdata_node_subject_console_verbs[0]; i++)
            if (iotdata_node_subject_console_verbs[i].subject == t)
                has = true;
        for (size_t i = 0; i < sizeof elsewhere / sizeof elsewhere[0]; i++)
            if (elsewhere[i] == t)
                has = true;
        if (has)
            covered++;
        else
            printf("  FAIL: subject '%s' (0x%02X) has NO console verb -- add one to "
                   "iotdata_node_console_subject.h, or name its own handler in this test\n", nm, t);
        if (!has)
            fails++;
    }
    CHECK(named > 0, "the protocol names some reportable subjects, so this guard is looking at something");
    CHECK(covered == named, "EVERY reportable subject has a console door -- the guarantee, as a test and not a comment");
    printf("     %u reportable subject(s), %u with a door, %u excluded as not reportable\n", named, covered, excluded);

    /* AND THE EXCLUDED SET IS PINNED, so it cannot grow quietly. A subject made non-reportable
       later would otherwise slip out of the guarantee above without anybody choosing that. */
    CHECK(excluded == 1u, "exactly ONE named subject is not reportable, so nothing has quietly left the guarantee");
    CHECK(!iotdata_node_tlv_is_reportable(IOTDATA_NODE_TLV_DISCRIMINATOR), "and it is DISCRIMINATOR: opaque bytes, a hash-changer, with nothing to read");
}

// --- 2: the verb table is internally sound -------------------------------------------------------

static void test_verb_table(void) {
    printf("2. the verb table\n");
    const size_t n = sizeof iotdata_node_subject_console_verbs / sizeof iotdata_node_subject_console_verbs[0];
    bool all_four = true, all_real = true, dup_verb = false, dup_subject = false;
    for (size_t i = 0; i < n; i++) {
        const char *const v = iotdata_node_subject_console_verbs[i].verb;
        if (!v || strlen(v) != 4u)
            all_four = false;
        if (!iotdata_node_subject_name(iotdata_node_subject_console_verbs[i].subject))
            all_real = false;
        for (size_t j = i + 1; j < n; j++) {
            if (v && iotdata_node_subject_console_verbs[j].verb && !strcmp(v, iotdata_node_subject_console_verbs[j].verb))
                dup_verb = true;
            if (iotdata_node_subject_console_verbs[i].subject == iotdata_node_subject_console_verbs[j].subject)
                dup_subject = true;
        }
    }
    /* FOUR LETTERS BECAUSE THE AIR USES FOUR. The console agreeing with the control tool's
       vocabulary is the whole reason the table is written down once -- see the house note on
       control-vocabulary drift, where a rename rotted a parallel table for six days. */
    CHECK(all_four, "every verb is four letters, as the air's verbs are");
    CHECK(all_real, "every verb names a subject the protocol actually has");
    CHECK(!dup_verb, "no verb appears twice -- the console would register the second untypeably");
    CHECK(!dup_subject, "no subject appears twice, so a verb cannot shadow another's subject");

    /* AND `report` IS NOT IN HERE, which is the distinction that cost a conversation: `report
       <subject>` is a STIMULUS that hands a frame to the transport, while `requ` is a SUBJECT whose
       report is the inventory of what may be asked. On the air `requ X` answers ABOUT X and never
       WITH X, so a console that made them one verb would contradict the wire. */
    CHECK(_iotdata_node_subject_console_of("report") < 0, "`report` is NOT a subject verb: a stimulus and a subject are different things");
    CHECK(_iotdata_node_subject_console_of("requ") == IOTDATA_NODE_TLV_REQUEST, "`requ` is, and it names REQUEST");
    CHECK(_iotdata_node_subject_console_of("vari") == IOTDATA_NODE_TLV_VARIANT, "`vari` names VARIANT, not `vars`");
    CHECK(_iotdata_node_subject_console_of("ctrl") == IOTDATA_NODE_TLV_CONTROL, "`ctrl` names CONTROL");
    CHECK(_iotdata_node_subject_console_of("sideways") < 0, "a word that is not a verb resolves to nothing");
    CHECK(_iotdata_node_subject_console_of(NULL) < 0, "and NULL does too, rather than indexing a table");
}

// --- 3: the three outcomes, which are not one ----------------------------------------------------

static void test_outcomes(void) {
    printf("3. nothing attached / refused / empty / built\n");

    iotdata_node_subject_console_attach(NULL);
    run_verb("vari");
    CHECK(cap_has("no builder attached"), "with nothing attached it says so, naming the subject, and does not crash");
    CHECK(cap_has("variant"), "and names the subject it could not read");

    iotdata_node_subject_console_attach(script_build);

    /* A REFUSAL AND AN EMPTY REPORT ARE DIFFERENT ANSWERS, and collapsing them is the exact mistake
       the VARIANT work was about: a node that reports an EMPTY suite is telling the truth loudly,
       while one that cannot report the subject at all is a different fact. A reader who saw one
       message for both would not know which node they had. */
    script_set(NULL, -1);
    run_verb("vari");
    CHECK(cap_has("does not report"), "a builder that REFUSES reads as 'this node does not report it'");
    CHECK(!cap_has("EMPTY"), "and is not described as empty, which would be a different claim");

    script_set(NULL, 0);
    run_verb("vari");
    CHECK(cap_has("0 byte(s)"), "an EMPTY report says it is empty");
    CHECK(cap_has("EMPTY, which is an answer and not a gap"), "and says explicitly that empty is an answer");

    /* AND THE VERB CHOOSES THE SUBJECT -- asserted because argv[0] is the only thing that carries
       it, so a handler that ignored it would pass every other test in this file. */
    script_set(NULL, 0);
    run_verb("recv");
    CHECK(script_saw_subject == IOTDATA_NODE_TLV_RECEIVE, "the builder is asked for the subject the VERB named");
    run_verb("diag");
    CHECK(script_saw_subject == IOTDATA_NODE_TLV_DIAGNOSTICS, "and a different verb asks for a different subject");
}

// --- 4: ONE LINE, ONE emit() ---------------------------------------------------------------------

static void test_one_emit_per_line(void) {
    printf("4. one line, one emit -- the bug the hardware found\n");
    iotdata_node_subject_console_attach(script_build);

    /* A 24-BYTE PRINTABLE VALUE. Rendered a byte at a time this was 24 emits and 24 `C (ms)` tags;
       rendered properly it is one. The header line is the other emit, so three keys is four calls. */
    uint8_t kv[64];
    iotdata_kvr_t w;
    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add(&w, 0x01, "abcdefghijklmnopqrstuvwx", 24u);
    (void)iotdata_kvr_add_u8(&w, 0x02, 7u);
    (void)iotdata_kvr_add_flag(&w, 0x03);
    script_set(kv, (int)w.len);

    run_verb("vari");
    CHECK(cap_calls == 4u, "three keys and a header render in exactly FOUR emit calls, not one per byte");
    printf("     %u emit call(s) for 3 keys\n", cap_calls);

    /* AND THE VALUE SURVIVED IN ONE PIECE, which is the half a call count cannot show: a renderer
       that emitted once and truncated at the first byte would pass the count and fail the reader. */
    CHECK(cap_has("abcdefghijklmnopqrstuvwx"), "and the whole value is on its line");
}

// --- 5: how a value reads ------------------------------------------------------------------------

static void test_value_rendering(void) {
    printf("5. how a value reads\n");
    iotdata_node_subject_console_attach(script_build);
    uint8_t kv[128];
    iotdata_kvr_t w;

    /* THE SIGN TRAP, WHICH IS A REAL DEFECT THIS PROTOCOL HAS ALREADY SHIPPED ONCE: the keydef
       carries a key's WIDTH and not its SIGN, so `mesh_parent_rssi_dbm` published 215 for a parent
       at -41 dBm. A console renderer cannot know either, so it must not GUESS -- it prints both
       readings and lets the reader choose. Asserting both is asserting that it did not pick. */
    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add_u8(&w, 0x01, 0xD7u); /* 215 unsigned, -41 signed */
    script_set(kv, (int)w.len);
    run_verb("vari");
    CHECK(cap_has("215"), "a high-bit byte shows its UNSIGNED reading");
    CHECK(cap_has("signed -41"), "and its SIGNED one beside it, because the keydef says which width but never which sign");

    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add_u8(&w, 0x01, 0x2Au);
    script_set(kv, (int)w.len);
    run_verb("vari");
    CHECK(cap_has("42"), "a low value reads as itself");
    CHECK(!cap_has("signed"), "with no signed reading offered, because there is no ambiguity to report");

    /* A NUL-SEPARATED LIST IS THE SHAPE VARIANT'S `labels` ACTUALLY HAS, and it is the one value a
       reader most wants to see -- so NUL renders as `|` rather than dropping the whole value to hex.
       Measured on hardware: without this, `battery|link|environment|...` was 100 hex bytes. */
    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add(&w, 0x01, "wind\0rain\0solar\0", 16u);
    script_set(kv, (int)w.len);
    run_verb("vari");
    CHECK(cap_has("\"wind|rain|solar|\""), "a NUL-separated label list renders readably, with | for the separators");

    /* AND A VALUE THAT IS NOT TEXT MUST NOT BE PRINTED AS IF IT WERE. */
    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add(&w, 0x01, "\x01\x02\xFE\xFF\x7F\x80\x11\x12", 8u);
    script_set(kv, (int)w.len);
    run_verb("vari");
    CHECK(cap_has("0102FEFF7F801112"), "a binary value falls back to hex rather than being mangled into text");

    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add_flag(&w, 0x01);
    script_set(kv, (int)w.len);
    run_verb("vari");
    CHECK(cap_has("(present)"), "a key with no value is PRESENT, which is what a capability inventory is made of");
}

// --- 6: names, and the absence of them -----------------------------------------------------------

static void test_names(void) {
    printf("6. key names, and the honest answer when there is none\n");
    iotdata_node_subject_console_attach(script_build);
    uint8_t kv[64];
    iotdata_kvr_t w;

    /* A REAL KEY OF A REAL SUBJECT, resolved through the same table the gateway renders JSON from --
       so this asserts the console and the wire agree about what a key is CALLED. */
    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add_u8(&w, IOTDATA_NODE_RECEIVE_DURATION_S, 30u);
    script_set(kv, (int)w.len);
    run_verb("recv");
    CHECK(cap_has("duration-s"), "a key prints under the protocol's own name for it");
    CHECK(!cap_has("(unnamed)"), "and is not reported as unnamed");

    /* AND A KEY THE TABLE CANNOT NAME IS SAID OUT LOUD WITH ITS NUMBER. Printing it blank would
       hide a builder/keydef disagreement, which is the shape of the bug that published
       `content_persistent` as a number for want of any decoder at all. */
    iotdata_kvr_init(&w, kv, sizeof(kv));
    (void)iotdata_kvr_add_u8(&w, 0xEEu, 1u);
    script_set(kv, (int)w.len);
    run_verb("recv");
    CHECK(cap_has("(unnamed)"), "a key this build cannot name says so");
    CHECK(cap_has("0xEE"), "and prints the number, so the disagreement is traceable");
}

// --- 7: bounds -----------------------------------------------------------------------------------

static void test_bounds(void) {
    printf("7. bounds\n");
    iotdata_node_subject_console_attach(script_build);

    /* THE LONGEST VALUE THE PROTOCOL CAN CARRY, rendered as hex, is twice as long as any console
       line: 255 bytes is 510 digits. It must TRUNCATE, not overflow -- and the report's own byte
       count is printed above it so a truncated line cannot be read as the whole value. */
    uint8_t kv[IOTDATA_NODE_CONSOLE_SUBJECT_BYTES];
    uint8_t big[200];
    memset(big, 0xAB, sizeof(big));
    iotdata_kvr_t w;
    iotdata_kvr_init(&w, kv, sizeof(kv));
    const bool added = iotdata_kvr_add(&w, 0x01, big, (uint8_t)sizeof(big));
    CHECK(added, "a 200-byte value fits in the kv buffer, so the bound below is actually exercised");
    script_set(kv, (int)w.len);
    run_verb("vari");
    CHECK(cap_len < CAP_MAX - 1u, "rendering it did not run away");
    CHECK(cap_has("byte(s)"), "and the report's own length is still reported, which is how a reader spots a truncated line");

    /* A REPORT THAT IS NOT IN KV FORM AT ALL. One byte cannot be a pair, so the walker yields
       nothing -- and saying nothing would read as an empty report, which it is not. */
    const uint8_t odd[1] = { 0x7F };
    script_set(odd, 1);
    run_verb("vari");
    CHECK(cap_has("no key/value pairs decoded"), "a non-kv report says it could not be decoded, rather than looking empty");

    /* AND argc/argv AS THE CONSOLE CAN ACTUALLY DELIVER THEM. The first argument is asserted not
       guarded per the context-pointer contract, but argv is input and is guarded. */
    cap_reset();
    iotdata_node_subject_console(cap_emit, 1000u, 0, NULL);
    CHECK(cap_calls > 0u, "argc=0 with a NULL argv is answered rather than crashing");
    char *argv_null[1] = { NULL };
    cap_reset();
    iotdata_node_subject_console(cap_emit, 1000u, 1, argv_null);
    CHECK(cap_calls > 0u, "and so is an argv whose first entry is NULL");
}

int main(void) {
    printf("test_node_console_subject: one console verb per node TLV\n\n");
    test_every_subject_has_a_door();
    test_verb_table();
    test_outcomes();
    test_one_emit_per_line();
    test_value_rendering();
    test_names();
    test_bounds();
    printf("\n%s\n", fails == 0 ? "all ok" : "FAILURES");
    return fails == 0 ? 0 : 1;
}
