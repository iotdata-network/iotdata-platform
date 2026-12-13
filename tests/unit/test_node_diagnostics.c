// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_diagnostics.c - host tests for iotdata_node_diagnostics.h.
//
// Built and run TWICE, with the recorder compiled in and compiled out, because the second build is
// the one that used to be wrong. When the scaffolding lived in each app, turning the recorder off
// meant deleting a block of code and hoping nothing referred to it; the point of the header is that
// the same source builds either way and that the disabled node still answers honestly -- it keeps
// no diagnostics, rather than claiming an empty recorder.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
/* the d_ layer the recorder leans on: RTC_NOINIT_ATTR for the reset-surviving ring, and
   hw_time_ms() for its clock -- platform first, then common, as everywhere else */
#include "device/d_platform_linux.h"
#include "device/d_common.h"
/* the STATUS groups this build has, before status.h seals the set (see the umbrella) */
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"

#define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#include "iotdata_node_diagnostics.h"
#include "iotdata_node_diagnostics_power.h"   /* a SECOND tag to filter on: one mandatory addition, which is what the filter words need to be testable at all */
/* THE DELIBERATE-LOSS MODULE, BEFORE THE CONSOLE THAT COMPOSES ITS VERB. `diag drop` is guarded on
   this header's own include guard rather than on a platform #if (the seam contract), so the include
   ORDER is the dependency -- and a suite that included it afterwards would compile, run, and find
   `diag drop` an unknown word. That is the failure this ordering is asserted against below. */
#include "iotdata_node_drop.h"
#include "iotdata_node_console_diagnostics.h" /* the `diag` console words moved here */

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* where output goes, so a test can read what an operator would see */
static char g_said[64][160];
static int g_lines = 0;
static void say(const char *const line) {
    if (g_lines < 64)
        snprintf(g_said[g_lines++], sizeof(g_said[0]), "%s", line);
}
static void said_reset(void) {
    g_lines = 0;
}
__attribute__((unused)) static bool said_contains(const char *const want) {
    for (int i = 0; i < g_lines; i++)
        if (strstr(g_said[i], want) != NULL)
            return true;
    return false;
}

/* TWELVE WORDS AND NOT EIGHT, since 2026-12-12: a complete drop rule is nine
   (`diag drop txrx ranges 001011 chunk 7 every 3`) and the helper silently truncated at eight, so
   the longest command the console accepts could not be typed at it here. A test harness that
   quietly drops the end of a line tests a shorter command than the one written down. */
static int argv_of(const char *const line, char *buf, size_t size, char **out) {
    snprintf(buf, size, "%s", line);
    int argc = 0;
    for (char *p = strtok(buf, " "); p != NULL && argc < 12; p = strtok(NULL, " "))
        out[argc++] = p;
    return argc;
}
static bool console(const char *const line) {
    char buf[160], *v[12];
    const int argc = argv_of(line, buf, sizeof(buf), v);
    return iotdata_node_diagnostics_console(1000u, argc, v);
}

#if IOTDATA_NODE_DIAGNOSTICS
/* --- `diag panic` CANNOT BE TESTED IN PROCESS, because it works by not returning ------------------
 *
 * It is the only recorder word that aborts, and the two things worth pinning are the two a reader
 * cannot check by eye: that it REALLY goes (a verb that merely logged would be a measurement
 * instrument that silently measures nothing), and that it WARNS BEFORE IT GOES, in that order.
 *
 * THE ORDER IS THE PART WITH HISTORY. The first draft of this verb (2026-12-08) called
 * iotdata_node_diagnostics_tick() on the way out, meaning to validate the canaries -- and tick
 * FLUSHES on its own schedule, which would have persisted the staged pool and destroyed the exact
 * condition the verb exists to create. The fix was "say the line, then go, and nothing else". A
 * child that aborts without the line having reached the operator is that bug returning.
 *
 * WHY A FILE AND NOT THE TEST'S OWN say(): g_said is memory, and the child's memory dies with it.
 * The emit pointer is the seam, so the child installs one that writes THROUGH to a file; the parent
 * reads what an operator would have seen. (The staged-pool question itself is not asked here: this
 * build is BLACKBOX_PERSIST_NONE, where flush is a no-op. It was answered on silicon instead --
 * `diag stat` after a real panic reported adopted=16rec/782b against a pre-panic pool of 753b.) */
static FILE *g_panic_out = NULL;
static void panic_say_through(const char *const line) {
    if (g_panic_out != NULL) {
        fprintf(g_panic_out, "%s\n", line);
        (void)fflush(g_panic_out); /* BEFORE the abort, or the warning dies in a buffer */
    }
}
static void test_panic(const char *const path) {
    printf("\n-- `diag panic`, which is tested by watching it die\n");
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        g_panic_out = fopen(path, "we");
        (void)iotdata_node_diagnostics_emit_set(panic_say_through);
        char buf[] = "diag panic", *v[2] = { buf, buf + 5 };
        buf[4] = '\0'; /* "diag" "panic", argv-style, without strtok's static state */
        (void)iotdata_node_diagnostics_console(1000u, 2, v);
        /* REACHED ONLY IF IT DID NOT ABORT, which is itself the failure: exit 0 so the parent's
           WIFSIGNALED check reports it rather than reading a crash that never happened as a pass. */
        _exit(0);
    }
    if (pid < 0) {
        CHECK(false, "fork failed, so `diag panic` was never put to the test");
        return;
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "`diag panic` really aborts the node -- it does not merely say it will");
    char seen[256] = { 0 };
    FILE *const f = fopen(path, "re");
    if (f != NULL) {
        (void)fread(seen, 1, sizeof(seen) - 1, f);
        (void)fclose(f);
    }
    (void)remove(path);
    CHECK(strstr(seen, "crashing NOW") != NULL, "and it warned the operator FIRST, which is the half a flush-on-the-way-out would have broken");
    CHECK(strstr(seen, "NOT flushed") != NULL, "naming the one property that makes the measurement worth taking");
}
#endif /* IOTDATA_NODE_DIAGNOSTICS -- at 0 the console is a stub: no panic verb, so nothing to watch die */

int main(void) {
#if IOTDATA_NODE_DIAGNOSTICS
    printf("iotdata_node_diagnostics: the recorder compiled IN\n\n");
#else
    printf("iotdata_node_diagnostics: the recorder compiled OUT\n\n");
#endif
    (void)iotdata_node_diagnostics_emit_set(say);

    printf("starting it\n");
    const bool up = iotdata_node_diagnostics_begin(IOTDATA_NODE_REASON_POWER_ON, true);
#if IOTDATA_NODE_DIAGNOSTICS
    CHECK(up && iotdata_node_diagnostics_ready(), "it started");
    CHECK(iotdata_node_diagnostics_handle() != NULL, "and there is a handle for an app's own records");
#else
    CHECK(!up && !iotdata_node_diagnostics_ready(), "there is nothing to start");
    CHECK(iotdata_node_diagnostics_handle() == NULL, "and no handle to hand out");
#endif

    printf("what it recorded\n");
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_START, 0);
    size_t cursor = 0;
    uint32_t budget = 0; /* the walk's own bound: see iotdata_node_diag_fn */
    char rec[160];
    int records = 0;
    while (iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) > 0)
        records++;
#if IOTDATA_NODE_DIAGNOSTICS
    CHECK(records == 2, "the boot it was started with, and the event after it");
#else
    CHECK(records == 0, "nothing, because nothing records");
#endif

    printf("what it tells a node to advertise\n");
    /* whatever the list says, the handler must service exactly that and no more: a key advertised
       and not serviced sends a manager on a wild goose chase, and one serviced but not advertised
       is a command nobody knows to send */
    const unsigned advertised = IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTIONS_COUNT; /* a variable: the count is 0 in one of the two builds */
    for (unsigned i = 0; i < advertised; i++) {
        const uint8_t subject = iotdata_node_diagnostics_control_actions[i * 2], action = iotdata_node_diagnostics_control_actions[i * 2 + 1];
        if (!iotdata_node_diagnostics_control(subject, action, NULL, 0))
            printf("  FAIL: advertises %02X/%02X but does not service it\n", subject, action), fails++;
        /* THE RECORDER, NOT ITS REPORT (2026-12-06): a verb hangs off the subsystem it is done to,
           and DIAGNOSTICS (0x06) is only the report the recorder produces. */
        if (subject != IOTDATA_NODE_SUBJECT_RECORDER)
            printf("  FAIL: advertises %02X/%02X, which is not a RECORDER action\n", subject, action), fails++;
    }
    CHECK(!iotdata_node_diagnostics_control(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_REBOOT, NULL, 0), "and refuses what is not its own");
#if IOTDATA_NODE_DIAGNOSTICS
    /* FOUR SINCE 2026-12-10: inject joined them -- raw bytes at the radio, which a SENSOR can only
       be asked for this way because it sleeps and has no console to stand at. */
    CHECK(IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTIONS_COUNT == 4, "enable, clear, dump and inject");
    CHECK(IOTDATA_NODE_DIAGNOSTICS_PULL != NULL && IOTDATA_NODE_DIAGNOSTICS_CONTROL != NULL, "hooks a node can install");
#else
    CHECK(IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTIONS_COUNT == 0, "it advertises nothing");
    /* NULL rather than an inert function: that is how the node layer tells "keeps no diagnostics"
       from "keeps a recorder that happens to be empty" */
    CHECK(IOTDATA_NODE_DIAGNOSTICS_PULL == NULL && IOTDATA_NODE_DIAGNOSTICS_CONTROL == NULL, "and installs no hooks");
#endif

    /* that loop just serviced CLEAR, which is what CLEAR does -- put something back to read */
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_START, 0);

    printf("the console words, which have no wire equivalent\n");
    said_reset();
    const bool stat = console("diag stat");
    CHECK(!console("diag sideways"), "an unknown word is not ours");
    CHECK(!console("diag"), "nor a bare verb");
#if IOTDATA_NODE_DIAGNOSTICS
    CHECK(stat && said_contains("enabled="), "`diag stat` says how the store stands");
    said_reset();
    CHECK(console("diag flush") && g_lines > 0, "`diag flush` answers");
    said_reset();
    CHECK(console("diag filter add LC") && said_contains("filter="), "`diag filter` echoes the result");
#else
    CHECK(!stat, "there is no recorder to ask about");
#endif

    printf("a dump drains a chunk at a time\n");
    said_reset();
    iotdata_node_diagnostics_dump_start();
    int passes = 0;
    while (iotdata_node_diagnostics_pump() && passes < 100)
        passes++;
#if IOTDATA_NODE_DIAGNOSTICS
    CHECK(said_contains("dump begin") && said_contains("dump end"), "it begins and it ends");
    CHECK(said_contains("LC,"), "with the records in between");
    /* the pump must stop rather than loop: a dump that never ends is a loop that never runs */
    CHECK(!iotdata_node_diagnostics_pump(), "and does not restart itself");
#else
    CHECK(g_lines == 0 && passes == 0, "nothing to dump, and nothing said about it");
#endif

#if IOTDATA_NODE_DIAGNOSTICS
    /* EVERY FILTER WORD, BECAUSE THE AUTOMATED SYSTEM TESTS TYPE THEM IN THEIR SETUP. Until today
     * only `add` was driven, and the filter is what makes a diagnostics system test deterministic:
     * a store filtered to ONE tag contains exactly the records the test put there, so "dump it and
     * expect K records" is an assertion rather than a hope. Every word below is a step a setup can
     * take, and a setup step that fails SILENTLY makes every assertion after it meaningless --
     * which is exactly what `clear` does. See doc/node.md finding 33. */
    printf("the filter words, which are the system tests' own setup\n");
    said_reset();
    CHECK(console("diag filter") && said_contains("filter="), "a bare `diag filter` SHOWS where the filter stands without changing it -- a setup has to be able to ask");
    said_reset();
    CHECK(console("diag filter sideways"), "an unknown subcommand is still OUR word -- we answer with the usage rather than letting the app see `diag` as unknown ..");
    CHECK(said_contains("off|include|exclude"), ".. and the answer names every word there is, which is what an operator at a bench needs");

    /* AND NOW WHAT THEY DO, which the console cannot show: the only proof is a record that was or
       was not stored. `filter=` in the status line says the mode; it does not say that insert
       honours it. */
    iotdata_node_bb_power_event_t tagged = IOTDATA_NODE_BB_POWER_EVENT_INIT(0);
    tagged.mv = 3700;
    blackbox_status_t st;
    uint32_t was_filtered = 0;
    /* ASSERT ON `count`, NOT ON `inserted`. blackbox.h calls inserted "records accepted since
       init/clear (monotonic)" and blackbox_clear() does NOT reset it -- it zeroes pool_len, count
       and stored_bytes and leaves inserted, dropped and filtered alone. `count` is the live record
       count and is the only one of them a clear makes meaningful. The comment is wrong rather than
       the code; worth a one-line correction next time that file is open. */
#define _FILTER_CASE(stored_, filtered_, msg_) \
    do { \
        (void)blackbox_status(iotdata_node_diagnostics_handle(), &st); \
        if (st.count != (stored_) || (st.filtered - was_filtered) != (filtered_)) \
            printf("     [got count=%u filtered=+%u, wanted count=%u filtered=+%u]\n", (unsigned)st.count, (unsigned)(st.filtered - was_filtered), (unsigned)(stored_), (unsigned)(filtered_)); \
        CHECK(st.count == (stored_) && (st.filtered - was_filtered) == (filtered_), msg_); \
        was_filtered = st.filtered; \
    } while (0)

    iotdata_node_diagnostics_clear();
    CHECK(console("diag filter clear") && console("diag filter off"), "`off` is a word");
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    iotdata_node_diagnostics_power(&tagged);
    _FILTER_CASE(2u, 0u, "and with the filter OFF both records are stored");

    /* AND EACH CASE STARTS FROM A KNOWN FILTER, which is not pedantry: the console-words group
       three screens up types `diag filter add LC`, this block inherited it, and INCLUDE then
       stored BOTH records -- looking like a broken filter when it was obeying a list with two tags
       in it. The group below says a test that leaves global state breaks the next one; this is that
       sentence happening inside one file. */
    iotdata_node_diagnostics_clear();
    CHECK(console("diag filter clear") && console("diag filter include") && console("diag filter add PWE"), "`include` plus `add <tag>` are words");
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    iotdata_node_diagnostics_power(&tagged);
    _FILTER_CASE(1u, 1u, "INCLUDE PWE stores the PWE and refuses the lifecycle record -- the mode that makes a dump test deterministic, and nothing had ever checked that insert honours it");

    iotdata_node_diagnostics_clear();
    CHECK(console("diag filter exclude"), "`exclude` is a word -- and the LIST survives a mode change, which is what makes this the same list with the opposite verdict");
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    iotdata_node_diagnostics_power(&tagged);
    _FILTER_CASE(1u, 1u, "EXCLUDE PWE stores the other one instead -- the same list, the opposite verdict");

    iotdata_node_diagnostics_clear();
    CHECK(console("diag filter remove PWE"), "`remove <tag>` is a word");
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    iotdata_node_diagnostics_power(&tagged);
    _FILTER_CASE(2u, 0u, "and with the tag removed an EXCLUDE list of nothing excludes nothing");

    /* THE TRAP, pinned here in the words a setup would actually type rather than at handle level.
       `clear` is not "clear the list", it is "clear the filter": the MODE goes off with it. So the
       obvious way to swap one filter for another -- set the mode, clear the old tags, add the new
       one -- records EVERYTHING, and a system test whose setup did that would pass its dump
       assertion for entirely the wrong reason, or hang on finding 40's margin. */
    iotdata_node_diagnostics_clear();
    CHECK(console("diag filter include") && console("diag filter add PWE") && console("diag filter clear"), "a setup swapping one filter for another: include, then clear the old tags ..");
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    iotdata_node_diagnostics_power(&tagged);
    _FILTER_CASE(2u, 0u, ".. AND THE FILTER IS NOW OFF, NOT EMPTY: `clear` takes the mode with it, so that sequence records everything. Finding 33 -- set the mode AFTER the clear, every time");

    /* so the order that actually works, which is what the system tests will use */
    iotdata_node_diagnostics_clear();
    CHECK(console("diag filter clear") && console("diag filter include") && console("diag filter add PWE"), "clear FIRST, then the mode, then the tag");
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_WAKE, 0);
    iotdata_node_diagnostics_power(&tagged);
    _FILTER_CASE(1u, 1u, "and THAT order filters -- the sequence every diagnostics system test's setup must use");

    iotdata_node_diagnostics_clear();
    CHECK(console("diag filter off"),
          "left OFF for whatever runs next: a filter is global state, and a group that leaves one on breaks the NEXT group rather than itself -- which this one did on its first run, to the dump group three screens below");
#undef _FILTER_CASE
#endif

#if IOTDATA_NODE_DIAGNOSTICS
    /* --- `diag drop`: THE DOOR, NOT THE GRAMMAR ---------------------------------------------------
     *
     * WHAT IS BEING TESTED HERE AND NOT IN test_node_drop.c. The words themselves have a suite of
     * their own, where the parse now lives (it moved out of this file on 2026-12-12, when the
     * gateway needed the same verb through MQTT). What only THIS file can show is the SEAM: that
     * the console's dispatch claims the word, and that it hands the module the words AFTER `drop`
     * and not the whole line. `argv + 2` is one expression, it is the only console-specific code
     * left, and getting it wrong would make every rule off by one word -- `drop` read as the
     * direction, which refuses, so the symptom is a verb that never arms anything.
     *
     * AND THAT THE INCLUDE ORDER HOLDS. The verb exists only because iotdata_node_drop.h was
     * included above this file; include it after, and the word is simply unknown. That is a silent
     * failure in an application, so it is an assertion here. */
    printf("`diag drop`, which is this file's door onto another module's words\n");
    iotdata_node_drop_clear();
    said_reset();
    CHECK(console("diag drop"), "the console claims the word, which is what the include order above buys");
    CHECK(said_contains("nothing armed"), "and an unarmed node says so rather than nothing at all");
    said_reset();
    CHECK(console("diag drop txrx ranges 001011 chunk 7 every 3"), "a complete rule, nine words of it, typed at the console");
    CHECK(said_contains("ARMED"), "it arms");
    /* THE PROOF THAT argv+2 IS RIGHT: every optional field arrived, in a command whose words would
       all be shifted by one if the slice were wrong. */
    CHECK(said_contains("001011") && said_contains("chunk 7") && said_contains("ranges every 3"), "and every word reached the module -- the whole of what the console's one expression has to get right");
    said_reset();
    CHECK(console("diag drop clear") && said_contains("cleared"), "`clear` reaches it too");
    CHECK(!iotdata_node_drop_armed(), "and the table is empty afterwards, so this group leaves no global state for the next one");
    /* THE HELP IS COMPOSED, NOT COPIED (IOTDATA_NODE_DROP_HELP), so it cannot describe a grammar
       the module does not have. Asserted because a help text is how an operator at a bench finds
       the verb at all, and the drop fragment is #define'd empty in a build without the module. */
    CHECK(strstr(IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP, "drop ") != NULL, "and `diag`'s own help names the verb");
    CHECK(strstr(IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP, "first|nth|every") != NULL, "with the module's own usage inside it");
#endif

    printf("clearing it\n");
    iotdata_node_diagnostics_clear();
    cursor = 0;
    CHECK(iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) == 0, "the store is empty");

#if IOTDATA_NODE_DIAGNOSTICS
    printf("a store that never opened\n");
    /* the failure mode this header exists to stop: blackbox_init leaves a NULL backend inside a
       non-NULL handle, and every call below used to reach straight through it */
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_BOOT, 0); /* a record IS there: only the guard hides it */
    _iotdata_node_diagnostics_ready = false;
    said_reset();
    iotdata_node_diagnostics_event(IOTDATA_NODE_BB_LC_STOP, 0);
    iotdata_node_diagnostics_flush();
    iotdata_node_diagnostics_enable(true);
    iotdata_node_diagnostics_clear();
    iotdata_node_diagnostics_tick(1000);
    /* AND SHUT AGAIN BEFORE ANYTHING IS ASSERTED, which this block did not do until 2026-12-02 --
       it had never been COMPILED, because the suite's -D named a macro that does not exist (see the
       Makefile). `iotdata_node_diagnostics_enable(true)` above is NOT a no-op when the recorder is
       off from boot: it is the one call that STARTS it, and on a host the file backend opens. So
       from that line onward this block -- named for a store that never opened -- was running
       against a LIVE one, and of its three claims two were simply false and the third passed
       because `clear()` had just emptied the ring rather than because the store was shut.
       The calls above keep their value, which is that none of them FAULTS while the store is shut.
       The claims below are about the answers, so they need the precondition back. */
    _iotdata_node_diagnostics_ready = false;
    said_reset();
    cursor = 0;
    CHECK(iotdata_node_diagnostics_pull(&cursor, &budget, rec, sizeof(rec)) == 0, "nothing is read from a store that is shut");
    CHECK(!iotdata_node_diagnostics_control(IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_CLEAR, NULL, 0), "no command is claimed, so a node answers 'not implemented here' rather than silently succeeding");
    iotdata_node_diagnostics_stat();
    CHECK(said_contains("unavailable"), "and an operator is told why");

    test_panic("/tmp/iotdata_test_panic_say.txt");
#endif

    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
