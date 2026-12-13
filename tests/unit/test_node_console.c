//
// test_node_console.c - the command console's dispatch, on the host.
//
// The console runs on both platforms: the USB-JTAG driver is behind #if defined(ESP_PLATFORM) and a
// host reads stdin through poll(), so everything below the transport -- tokenising, the built-in and
// application tables, name precedence -- is ordinary code that runs here.
//
// A skeleton over dispatch only. The transport is not tested (there is no terminal in a test run,
// and getc is written never to block precisely so that is harmless), and neither are the built-ins
// that report chip state, since on a host they have nothing to report.
//
// Handlers record what they were given rather than the test capturing stdout: what matters is that
// the right command ran with the right arguments, not how its reply was formatted.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h> /* pipe/dup2: a pipe on stdin is the only way to drive the TICK path here */

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
/* what the five built-in verbs need, now that none of them is compiled out on a host: the line
   and the log level from the d_ layer, and the two version answers the `vers` verb reports */
#include "device/d_platform_linux.h"
#include "device/d_common.h"
#include "device/d_format.h"
#include "device/d_console_linux.h"
#include "iotdata_node_utils.h" /* iotdata_node_reason_reset(), which `stat` reports */
#include "iotdata_node_version.h"
#include "iotdata_node_firmware.h"
#include "iotdata_node_console.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* ------------------------------------------------------------------------------------------- */

/* AT LEAST AS WIDE AS THE CONSOLE'S OWN argv, or this harness silently records fewer arguments than
   arrived -- the same class of defect as the one the boundary group below now tests for. Tied to
   the real limit rather than to a literal so it cannot be left behind when that moves (it was a
   bare 8 and the console's became 12 on 2026-12-12, which is a compile error here and not a quiet
   short read, because the indexing below is checked). */
#define SEEN_ARGV_MAX IOTDATA_NODE_CONSOLE_ARGC_MAX
static struct {
    const char *who;
    int argc;
    uint32_t now_ms;
    char argv[SEEN_ARGV_MAX][32];
} seen;

/* AND A LOG OF EVERY DISPATCH, not just the last one: once the tick path is under test a single
   buffer can hold two commands, and "both of them ran, in order" is the claim. */
#define RAN_MAX 16
static char ran[RAN_MAX][24];
static int ran_n = 0;

static void seen_reset(void) {
    memset(&seen, 0, sizeof(seen));
    memset(ran, 0, sizeof(ran));
    ran_n = 0;
}
static void record(const char *const who, const uint32_t now_ms, const int argc, char **const argv) {
    seen.who = who;
    seen.now_ms = now_ms;
    seen.argc = argc;
    for (int i = 0; i < argc && i < SEEN_ARGV_MAX; i++)
        (void)snprintf(seen.argv[i], sizeof(seen.argv[i]), "%s", argv[i]);
    if (ran_n < RAN_MAX)
        (void)snprintf(ran[ran_n++], sizeof(ran[0]), "%s", argc > 0 ? argv[0] : "");
}

static void cmd_alpha(__attribute__((unused)) const iotdata_node_console_emit_fn emit, const uint32_t now_ms, int argc, char **argv) {
    record("alpha", now_ms, argc, argv);
}
static void cmd_beta(__attribute__((unused)) const iotdata_node_console_emit_fn emit, const uint32_t now_ms, int argc, char **argv) {
    record("beta", now_ms, argc, argv);
}
/* tries to take `help`, which dispatch intercepts before either table */
static void cmd_help_impostor(__attribute__((unused)) const iotdata_node_console_emit_fn emit, const uint32_t now_ms, int argc, char **argv) {
    record("impostor", now_ms, argc, argv);
}

/* tries to take `vers`, which the built-in table owns */
static void cmd_vers_impostor(__attribute__((unused)) const iotdata_node_console_emit_fn emit, const uint32_t now_ms, int argc, char **argv) {
    record("impostor", now_ms, argc, argv);
}

/* defined with the sink group below, because installing a sink is the only thing it does */
static void cmd_upload(const iotdata_node_console_emit_fn emit, uint32_t now_ms, int argc, char **argv);

static const iotdata_node_console_t app_cmds[] = {
    { "alpha", cmd_alpha, "the first one" },
    { "beta", cmd_beta, NULL }, /* a NULL help must not crash `help` */
    { "help", cmd_help_impostor, "cannot have it" },
    { "vers", cmd_vers_impostor, "cannot have this either" },
    { "upload", cmd_upload, "installs a sink, so the mid-buffer handover is reachable" },
};

/* dispatch takes a mutable line because it tokenises in place with strtok, and the pass's clock
   because a handler is never allowed to read one of its own. */
static void feed_at(const uint32_t now_ms, const char *const s) {
    char line[128];
    (void)snprintf(line, sizeof(line), "%s", s);
    seen_reset();
    iotdata_node_console_dispatch(now_ms, line);
}

static void feed(const char *const s) {
    feed_at(1000u, s);
}

/* A STATIC line buffer, for the one test that needs strtok's saved pointer to stay valid after the
   call returns -- see the note in test_null. */
static char feed_static_buf[160];
static void feed_static(const uint32_t now_ms, const char *const s) {
    (void)snprintf(feed_static_buf, sizeof(feed_static_buf), "%s", s);
    seen_reset();
    iotdata_node_console_dispatch(now_ms, feed_static_buf);
}

/* ------------------------------------------------------------------------------------------- */
/* THE TICK PATH, which needs a transport. On a host that is stdin, so a pipe stands in for the
 * cable -- the same move test_node_console_content.c makes, and the only way the line accumulator
 * and the sink are reachable at all.
 *
 * THE PIPE STAYS OPEN for the life of these groups, which matters: console_line_read() latches
 * _console_open to false the first time read() returns 0, so a pipe closed between ticks would shut
 * the console for the rest of the process and every later group would silently test nothing. A
 * short read breaks the tick loop before it asks again, so an open-but-empty pipe is never read to
 * EOF.
 */
static int pipe_r = -1, pipe_w = -1, stdin_saved = -1;

static void wire_stdin(void) {
    int fds[2];
    CHECK(pipe(fds) == 0, "a pipe stands in for the cable");
    pipe_r = fds[0];
    pipe_w = fds[1];
    stdin_saved = dup(0);
    (void)dup2(pipe_r, 0);
}

static void unwire_stdin(void) {
    if (stdin_saved >= 0) {
        (void)dup2(stdin_saved, 0);
        (void)close(stdin_saved);
        stdin_saved = -1;
    }
    if (pipe_r >= 0)
        (void)close(pipe_r);
    if (pipe_w >= 0)
        (void)close(pipe_w);
    pipe_r = pipe_w = -1;
}

static void push_n(const void *const b, const size_t n) {
    CHECK(write(pipe_w, b, n) == (ssize_t)n, "the bytes went into the pipe");
}
static void push(const char *const s) {
    push_n(s, strlen(s));
}

/* STDOUT IS CAUGHT around every tick, because the console's replies go there and a test run should
   not be a transcript. Several groups also assert on what was said. */
static FILE *cap_file = NULL;
static int cap_saved = -1;
static char cap[4096];

static void cap_begin(void) {
    fflush(stdout);
    cap_file = tmpfile();
    cap_saved = dup(1);
    (void)dup2(fileno(cap_file), 1);
}

static const char *cap_end(void) {
    fflush(stdout);
    (void)dup2(cap_saved, 1);
    (void)close(cap_saved);
    cap_saved = -1;
    rewind(cap_file);
    const size_t n = fread(cap, 1u, sizeof(cap) - 1u, cap_file);
    cap[n] = '\0';
    (void)fclose(cap_file);
    cap_file = NULL;
    return cap;
}

/* push, tick, and hand back whatever the console said -- the unit every group below works in. */
static const char *pump(const uint32_t now_ms, const char *const s) {
    seen_reset();
    cap_begin();
    push(s);
    iotdata_node_console_tick(now_ms);
    return cap_end();
}

/* ------------------------------------------------------------------------------------------- */

/* THE LINE ACCUMULATOR. Everything here is reachable only through the tick, and none of it was
   covered: a line arrives in whatever pieces the transport felt like, and the console has to put it
   back together without executing anything it should not. */
static void test_line_accumulation(void) {
    printf("\na line is reassembled from whatever pieces the transport delivers\n");

    (void)pump(1000u, "alpha\n");
    CHECK(ran_n == 1 && strcmp(ran[0], "alpha") == 0, "a whole line in one write runs its command");

    /* CR IS DROPPED, not treated as part of the verb -- every terminal on a cable sends CRLF, so
       without this the command is "alpha\r" and nothing ever matches. */
    (void)pump(1000u, "alpha\r\n");
    CHECK(ran_n == 1 && strcmp(ran[0], "alpha") == 0, "a CRLF line ending leaves no carriage return on the verb");

    /* TWO COMMANDS IN ONE BUFFER both run, in order. A host that types fast, or a script that
       writes a block, delivers exactly this. */
    (void)pump(1000u, "alpha\nbeta\n");
    CHECK(ran_n == 2, "two lines in one write are two commands");
    CHECK(ran_n == 2 && strcmp(ran[0], "alpha") == 0 && strcmp(ran[1], "beta") == 0, "and they run in the order they arrived");

    /* A LINE SPLIT ACROSS TICKS waits for its newline, which is the whole reason there is a
       persistent line buffer rather than a per-tick one. */
    (void)pump(1000u, "al");
    CHECK(ran_n == 0, "a fragment with no newline runs nothing yet");
    (void)pump(1000u, "pha\n");
    CHECK(ran_n == 1 && strcmp(ran[0], "alpha") == 0, "and the rest of it completes the command on a later tick");

    /* A BARE NEWLINE is a blank line, which is explicitly nothing. */
    const char *out = pump(1000u, "\n");
    CHECK(ran_n == 0, "a bare newline runs nothing");
    CHECK(strstr(out, "unknown command") == NULL, "and does not complain about an empty verb");

    /* AND THE CLOCK IS THE TICK'S, through the accumulator as well as through dispatch. */
    (void)pump(777000u, "alpha\n");
    CHECK(seen.now_ms == 777000u, "the tick's clock reaches the handler, not one the console read itself");
}

/* THE OVERLONG LINE. The buffer is 128 bytes and a typed line can exceed it, so what happens then
 * is a real decision rather than an edge case -- and it used to be the wrong one.
 *
 * THE TAIL USED TO RUN. The accumulator reset its length at byte 128 and then kept going, so the
 * REMAINDER of the line accumulated from scratch and was dispatched at the newline: a too-long
 * command silently executed something assembled from its own middle. `drop it` meant drop the
 * first 127 bytes. */
static void test_overlong_line(void) {
    printf("\na line too long to hold runs nothing at all, not the half of it that fit\n");

    char big[IOTDATA_NODE_CONSOLE_LINE_MAX + 64];
    memset(big, 'z', sizeof(big));
    /* the tail spells a REAL command, which is what makes the old behaviour dangerous rather than
       merely untidy: "alpha" would have run, from the middle of a line nobody meant to send */
    memcpy(big + sizeof(big) - 6u, "alpha", 5u);
    big[sizeof(big) - 1u] = '\n';

    const char *out = pump(1000u, "");
    (void)out;
    seen_reset();
    cap_begin();
    push_n(big, sizeof(big));
    iotdata_node_console_tick(1000u);
    out = cap_end();
    CHECK(ran_n == 0, "NOTHING RAN -- and in particular not the command spelled in the discarded tail");
    CHECK(strstr(out, "too long") != NULL, "and the operator is told why, rather than left guessing");

    /* AND IT RECOVERS. A console that stayed confused after one long line would be worse than one
       that dropped it, so the next command must work normally. */
    (void)pump(1000u, "beta\n");
    CHECK(ran_n == 1 && strcmp(ran[0], "beta") == 0, "the next line runs normally: the drop does not poison the buffer");
}

/* ------------------------------------------------------------------------------------------- */
/* THE SINK -- the console's bulk path, which content uploads ride and which had no coverage.    */

static struct {
    size_t calls, bytes;
    uint8_t got[512];
    uint32_t now_ms;
    void *ctx;
    size_t take;    /* how much to claim per call; SIZE_MAX means "all of it" */
    bool overclaim; /* claim MORE than offered, which a buggy sink would */
} sk;

/* IT RECORDS ONLY WHAT IT CLAIMS TO HAVE TAKEN, not everything it was shown -- otherwise `bytes`
   measures the console's offer rather than the sink's appetite, and the partial-take case below
   cannot be told apart from the take-everything one. */
static size_t sink_fn(void *const ctx, const uint32_t now_ms, const uint8_t *const buf, const size_t len) {
    sk.calls++;
    sk.ctx = ctx;
    sk.now_ms = now_ms;
    const size_t claim = sk.overclaim ? len + 100u : ((sk.take == SIZE_MAX || sk.take > len) ? len : sk.take);
    const size_t keep = claim > len ? len : claim;
    const size_t room = sizeof(sk.got) - sk.bytes;
    const size_t copy = keep < room ? keep : room;
    memcpy(sk.got + sk.bytes, buf, copy);
    sk.bytes += copy;
    return claim;
}

static void sink_reset(void) {
    memset(&sk, 0, sizeof(sk));
    sk.take = SIZE_MAX;
}

/* a verb that installs the sink, so the "installed mid-buffer" transition is reachable */
static void cmd_upload(__attribute__((unused)) const iotdata_node_console_emit_fn emit, const uint32_t now_ms, int argc, char **argv) {
    record("upload", now_ms, argc, argv);
    iotdata_node_console_sink_set(sink_fn, &sk);
}

static void test_sink(void) {
    printf("\na sink takes the bytes the line reader would have taken, and gives them back when done\n");

    sink_reset();
    CHECK(!iotdata_node_console_sink_active(), "no sink to begin with");
    iotdata_node_console_sink_set(sink_fn, &sk);
    CHECK(iotdata_node_console_sink_active(), "and one once it is set");

    const char *out = pump(1000u, "RAWDATA\n");
    CHECK(sk.calls >= 1u, "the sink was offered the bytes");
    CHECK(sk.bytes == 8u && memcmp(sk.got, "RAWDATA\n", 8u) == 0, "ALL of them, newline included -- a sink is not line oriented");
    CHECK(ran_n == 0, "and no command ran: the verb table never saw them");
    CHECK(strstr(out, "unknown command") == NULL, "which is what it would have looked like if it had");
    CHECK(sk.ctx == &sk, "the context it was registered with came back with it");
    CHECK(sk.now_ms == 1000u, "and the tick's clock, not one of its own");
    CHECK(iotdata_node_console_sink_active(), "a sink that took everything is still installed");

    /* TAKING LESS THAN IT WAS OFFERED IS HOW A SINK SAYS IT IS FINISHED, and the remainder is a
       command again -- the documented case of a transfer ending with the next verb behind it in
       the same buffer. */
    iotdata_node_console_sink_clear();
    sink_reset();
    sk.take = 4u;
    iotdata_node_console_sink_set(sink_fn, &sk);
    (void)pump(1000u, "DATAalpha\n");
    CHECK(sk.bytes == 4u && memcmp(sk.got, "DATA", 4u) == 0, "the sink took the four bytes it wanted");
    CHECK(!iotdata_node_console_sink_active(), "TAKING LESS MEANS FINISHED: the sink was cleared");
    CHECK(ran_n == 1 && strcmp(ran[0], "alpha") == 0, "and the rest of the same buffer dispatched as a command");

    /* A SINK THAT CLAIMS MORE THAN IT WAS SHOWN. The clamp in the tick is belt-and-braces -- the
       enclosing loop condition is `i < n`, so an overshoot merely ends the loop and the chunk is
       never indexed out of bounds either way. REMOVING THE CLAMP DOES NOT FAIL ANYTHING HERE, and
       that was checked rather than assumed; what is asserted below is the observable contract. */
    sink_reset();
    sk.overclaim = true;
    iotdata_node_console_sink_set(sink_fn, &sk);
    const char *out2 = pump(1000u, "SHORT\n");
    CHECK(sk.calls == 1u, "the sink was called once");
    CHECK(iotdata_node_console_sink_active(), "an overclaim is CLAMPED TO THE WHOLE CHUNK, so it does not read as having finished early");
    CHECK(ran_n == 0, "and nothing was dispatched from beyond the end of the buffer");
    CHECK(strstr(out2, "unknown command") == NULL, "which is what a read past the end would most likely have looked like");

    /* INSTALLING A SINK DISCARDS A PART-TYPED LINE: those bytes belong to whoever was typing, not
       to the transfer, and carrying them in would corrupt its first bytes. */
    iotdata_node_console_sink_clear();
    sink_reset();
    (void)pump(1000u, "al"); /* a fragment, held in the line buffer */
    iotdata_node_console_sink_set(sink_fn, &sk);
    iotdata_node_console_sink_clear();
    const char *out3 = pump(1000u, "pha\n");
    /* `alpha` IS a registered verb and `pha` is not, so "nothing ran" is exactly the evidence: had
       the fragment been carried in, the line would have read `alpha` and the handler would have. */
    CHECK(ran_n == 0, "the fragment was dropped, so no handler ran -- in particular not alpha's");
    CHECK(strstr(out3, "unknown command 'pha'") != NULL, "the line arrived as 'pha' on its own, which is what the console says it saw");

    /* A VERB CAN INSTALL THE SINK AND ITS DATA CAN FOLLOW IN THE SAME BUFFER, which is why the sink
       is re-checked every byte rather than once per run. */
    iotdata_node_console_sink_clear();
    sink_reset();
    (void)pump(1000u, "upload\nPAYLOAD");
    CHECK(ran_n == 1 && strcmp(ran[0], "upload") == 0, "the verb ran");
    CHECK(sk.bytes == 7u && memcmp(sk.got, "PAYLOAD", 7u) == 0, "AND THE DATA BEHIND IT IN THE SAME BUFFER went to the sink it had just installed");

    /* CLEARING IS IDEMPOTENT, and setting a NULL handler is the same as clearing. */
    iotdata_node_console_sink_clear();
    iotdata_node_console_sink_clear();
    CHECK(!iotdata_node_console_sink_active(), "clearing twice is harmless");
    iotdata_node_console_sink_set(NULL, &sk);
    CHECK(!iotdata_node_console_sink_active(), "and a NULL handler is not a sink: setting one clears it");
    (void)pump(1000u, "alpha\n");
    CHECK(ran_n == 1 && strcmp(ran[0], "alpha") == 0, "so the line reader has the bytes again");
}

/* ------------------------------------------------------------------------------------------- */

static void test_boundaries(void) {
    printf("\nthe limits: how many arguments fit, and how long a line may be\n");

    /* THIS BLOCK USED TO PIN THE TRUNCATION, and it is worth saying so rather than quietly
     * rewriting it. Its words were: *"ARGC_MAX ARGUMENTS, AND THE REST ARE SILENTLY LOST. Worth
     * pinning rather than fixing: the cap is what keeps argv on the stack, and no verb here takes
     * eight arguments. But a caller that ever does will find them missing with nothing said, so it
     * is written down."* Every clause of that was true and the conclusion was wrong. A verb that
     * takes eight arguments arrived (`diag drop txrx ranges ABCDEF chunk 7 every 3`, nine words),
     * the ninth went missing with nothing said, and the orphaned `every` was read as content id
     * 0x00000E because every character of the word is a hex digit -- so the node armed a rule
     * nobody asked for and reported it ARMED. Found on the bench, 2026-12-12, by the first item
     * that typed the longest command this grammar has.
     *
     * A TEST THAT RECORDS CURRENT BEHAVIOUR IS INDISTINGUISHABLE FROM ONE THAT REQUIRES CORRECT
     * BEHAVIOUR, which is the lesson and is already written down elsewhere in this tree. The cap
     * still keeps argv on the stack; what changed is that exceeding it is a REFUSAL. See
     * test_too_many_words above for the rule, and friction.md P.34 for the shape. */
    feed("alpha a b c d e f g");
    CHECK(seen.argc == 8, "a line well inside argv's width arrives whole");
    CHECK(strcmp(seen.argv[7], "g") == 0, "with its last argument in place");

    /* THE LONGEST LINE THAT FITS, to the byte. The buffer is LINE_MAX and one byte of it is the
       terminator, so LINE_MAX-1 characters is the most that can be typed. */
    char just[IOTDATA_NODE_CONSOLE_LINE_MAX + 2];
    const size_t longest = IOTDATA_NODE_CONSOLE_LINE_MAX - 1u;
    memcpy(just, "alpha ", 6u);
    memset(just + 6, 'y', longest - 6u);
    just[longest] = '\n';
    seen_reset();
    cap_begin();
    push_n(just, longest + 1u);
    iotdata_node_console_tick(1000u);
    (void)cap_end();
    CHECK(ran_n == 1 && strcmp(ran[0], "alpha") == 0, "a line of exactly LINE_MAX-1 characters runs");
    CHECK(seen.argc == 2, "with its argument intact");

    /* ONE MORE THAN THAT IS THE DROP, which is the other side of the same boundary. */
    just[longest] = 'y';
    just[longest + 1u] = '\n';
    seen_reset();
    cap_begin();
    push_n(just, longest + 2u);
    iotdata_node_console_tick(1000u);
    const char *const out = cap_end();
    CHECK(ran_n == 0, "ONE CHARACTER MORE and the whole line is refused");
    CHECK(strstr(out, "too long") != NULL, "and said to be too long");
}

/* ------------------------------------------------------------------------------------------- */

/* A MALFORMED TABLE. Every one of these was a SEGFAULT until 2026-11-26, and three of them crashed
 * on the first unrecognised verb somebody typed rather than at startup -- so a device would work
 * perfectly until a human made a typo at the console.
 *
 * The usual cause is the one named in the message: the built-in table is NULL-terminated and the
 * application's is counted, and handing over a NULL-terminated table with a count that includes
 * the terminator is an easy mistake to make in the same header. */
static void test_null(void) {
    printf("\na malformed command table is survived, skipped, and complained about\n");

    static const iotdata_node_console_t t_null_name[] = { { "ok", cmd_alpha, "fine" }, { NULL, cmd_beta, "nameless" } };
    static const iotdata_node_console_t t_null_fn[] = { { "nofn", NULL, "no handler" } };

    /* A NAMELESS ENTRY: reported at init, skipped at dispatch, absent from `help`. */
    cap_begin();
    iotdata_node_console_init(t_null_name, 2u);
    const char *out = cap_end();
    CHECK(strstr(out, "NO NAME") != NULL, "init says which entry has no name, and guesses the usual cause");
    out = pump(1000u, "zzz\n");
    CHECK(strstr(out, "unknown command") != NULL, "an unrecognised verb is reported rather than faulting on the nameless entry");
    out = pump(1000u, "ok\n");
    CHECK(ran_n == 1 && strcmp(ran[0], "ok") == 0, "and the well-formed entry beside it still works");
    out = pump(1000u, "help\n");
    CHECK(strstr(out, "(null)") == NULL, "`help` does not print '(null)' for it -- printf(\"%s\", NULL) is undefined, not merely ugly");
    CHECK(strstr(out, "ok") != NULL, "but does list the entry that has a name");

    /* A NAMED ENTRY WITH NO HANDLER reads as a verb that is not there, which is what it is. */
    cap_begin();
    iotdata_node_console_init(t_null_fn, 1u);
    out = cap_end();
    CHECK(strstr(out, "NO HANDLER") != NULL, "init says so");
    out = pump(1000u, "nofn\n");
    CHECK(ran_n == 0, "typing it runs nothing -- rather than calling through a NULL pointer");
    CHECK(strstr(out, "unknown command") != NULL, "and it is reported as unknown, because unusable is indistinguishable from absent");

    /* A COUNT WITHOUT A TABLE. Guarded TWICE on purpose -- init normalises the count, and each loop
       that walks the table also checks the pointer -- so removing either one alone still passes
       here. That is defence in depth working, not a hole: only removing both brings the segfault
       back, which is what this pins. */
    cap_begin();
    iotdata_node_console_init(NULL, 3u);
    (void)cap_end();
    out = pump(1000u, "zzz\n");
    CHECK(strstr(out, "unknown command") != NULL, "a NULL table with a non-zero count behaves as no table at all");
    out = pump(1000u, "help\n");
    CHECK(strstr(out, "commands:") != NULL, "and `help` still lists the built-ins");
    out = pump(1000u, "vers\n");
    CHECK(strstr(out, "unknown command") == NULL, "and the built-ins still run");

    /* ZERO IS NOT A SPECIAL CASE, it is just an empty table. */
    cap_begin();
    iotdata_node_console_init(app_cmds, 0u);
    (void)cap_end();
    out = pump(1000u, "alpha\n");
    CHECK(ran_n == 0 && strstr(out, "unknown command") != NULL, "a count of zero registers nothing, even from a valid table");

    /* THE DISPATCH ITSELF, WITH NO LINE. Not reachable from the tick, which always hands it a
     * buffer -- but it is the one call here that takes a pointer, so it gets the same treatment as
     * the rest, and the failure mode is nastier than a fault: strtok(NULL, ...) as a FIRST call
     * RESUMES THE PREVIOUS TOKENISATION.
     *
     * SO THE PREVIOUS LINE HAS TO LEAVE SOMETHING BEHIND, or the test proves nothing. A line with
     * more tokens than argv holds does exactly that: the loop stops at ARGC_MAX with the tail
     * untokenised, and a resumed strtok hands back a word from the MIDDLE OF THE LAST COMMAND as
     * though somebody had typed it. (A first attempt used a short line, where strtok had already
     * reached the end and returned NULL by itself -- so the test passed with the guard removed.)
     *
     * THE BUFFER IS STATIC for this one. strtok keeps a pointer into whatever it was given, and the
     * other helpers here tokenise a buffer on their own stack -- so resuming would read a dangling
     * pointer, which is undefined behaviour of a different kind than the one under test. */
    cap_begin();
    iotdata_node_console_init(app_cmds, sizeof(app_cmds) / sizeof(app_cmds[0]));
    (void)cap_end();
    /* LONGER THAN argv BY SEVERAL WORDS, which is the precondition and the reason the count is
       written out rather than left at "a few more": the loop must STOP with strtok still holding a
       pointer into the middle of this line. Since 2026-12-12 such a line is also REFUSED, which
       changes what ran and changes nothing about the hazard -- the saved pointer is left mid-line
       either way, so this is still the only shape that can reach the bug. */
    cap_begin();
    feed_static(1000u, "alpha a b c d e f g h i j k ZZZ YYY");
    out = cap_end();
    CHECK(seen.who == NULL, "a line with more words than argv holds runs NOTHING, so no handler sees a command with its tail cut off");
    CHECK(strstr(out, "too many words") != NULL, "and it is said out loud rather than silently shortened");
    CHECK(ran_n == 0, "nothing ran, and strtok is nevertheless left pointing into the middle of that line");
    seen_reset();
    cap_begin();
    iotdata_node_console_dispatch(1000u, NULL);
    out = cap_end();
    CHECK(ran_n == 0, "dispatch with NO LINE runs nothing");
    CHECK(strstr(out, "YYY") == NULL, "AND DOES NOT RESUME the leftover token as a command of its own");
    CHECK(out[0] == '\0', "it says nothing at all");
}

/* ------------------------------------------------------------------------------------------- */

static void test_dispatch(void) {
    printf("\na registered command runs, and gets its own name as argv[0]\n");
    feed("alpha");
    CHECK(seen.who != NULL && strcmp(seen.who, "alpha") == 0, "alpha ran");
    CHECK(seen.argc == 1, "argc counts the verb");
    CHECK(strcmp(seen.argv[0], "alpha") == 0, "argv[0] is the verb, as documented");

    feed("beta");
    CHECK(seen.who != NULL && strcmp(seen.who, "beta") == 0, "beta ran");
}

static void test_arguments(void) {
    printf("\narguments split on spaces and tabs, and runs of them collapse\n");
    feed("alpha one two");
    CHECK(seen.argc == 3, "three tokens");
    CHECK(strcmp(seen.argv[1], "one") == 0 && strcmp(seen.argv[2], "two") == 0, "in order");

    feed("alpha\tone  \t two");
    CHECK(seen.argc == 3, "tabs and repeated spaces are one separator");
    CHECK(strcmp(seen.argv[2], "two") == 0, "and the last argument survives them");

    feed("alpha   ");
    CHECK(seen.argc == 1, "trailing whitespace adds no empty argument");
}

/* TOO MANY WORDS IS A REFUSAL AND NOT A SHORTER COMMAND (2026-12-12).
 *
 * WHAT THIS COST, because the assertion is dull and the bug was not. The limit was EIGHT words and
 * the longest legal command in the tree is NINE (`diag drop txrx ranges ABCDEF chunk 7 every 3`),
 * so the tokeniser dropped the final word. Nothing failed: the drop parser read a selector with no
 * count, fell through to its id branch, and `strtoul("every", NULL, 16)` returned 0xE -- every
 * character of the word is a hex digit. The node armed a rule aimed at object 0x00000E, printed
 * ARMED, and was indistinguishable from a healthy one.
 *
 * SO THE RULE IS GENERAL AND NOT ABOUT THAT COMMAND: a command with its tail cut off is a DIFFERENT
 * command, and the words a grammar puts last are its optional ones -- which is exactly where the
 * parts most likely to be wrong live. A console may refuse; it may not quietly rewrite. The
 * overlong LINE path has always obeyed that (it is swallowed to its newline and said out loud);
 * this is the same rule for the word count. */
static void test_too_many_words(void) {
    printf("\nmore words than argv can hold is REFUSED, not truncated to a different command\n");
    /* ONE INSIDE THE LIMIT RUNS, so this pins the boundary and not merely the refusal. */
    char at_max[160];
    int at = (int)snprintf(at_max, sizeof(at_max), "alpha");
    for (int i = 1; i < IOTDATA_NODE_CONSOLE_ARGC_MAX; i++)
        at += snprintf(at_max + at, sizeof(at_max) - (size_t)at, " w%d", i);
    feed(at_max);
    CHECK(seen.who != NULL && seen.argc == IOTDATA_NODE_CONSOLE_ARGC_MAX, "a line of exactly argv's width runs, with every word");

    char over[200];
    (void)snprintf(over, sizeof(over), "%s overflow", at_max);
    feed(over);
    CHECK(seen.who == NULL, "one word more runs NOTHING -- the handler is never reached with a line it cannot see all of");

    /* AND THE LIMIT IS BIG ENOUGH FOR THE GRAMMAR WE HAVE, which is the half an assertion on the
       mechanism alone would miss: a console that refuses correctly and cannot accept its own
       longest command is still a console nobody can drive. Nine words plus headroom. */
    CHECK(IOTDATA_NODE_CONSOLE_ARGC_MAX >= 9, "and argv is at least as wide as the longest command in this tree (`diag drop` with every optional word)");
}

static void test_blank_and_unknown(void) {
    printf("\na blank line does nothing at all, and an unknown verb runs nothing\n");
    feed("");
    CHECK(seen.who == NULL, "empty line dispatches nothing");
    feed("   \t ");
    CHECK(seen.who == NULL, "whitespace only dispatches nothing");
    feed("nosuchcommand");
    CHECK(seen.who == NULL, "an unknown verb runs no handler");
    feed("ALPHA");
    CHECK(seen.who == NULL, "dispatch is case sensitive");
}

static void test_help_is_not_overridable(void) {
    printf("\n`help` is intercepted before either table, so it cannot be taken\n");
    /* app_cmds registers a `help` of its own above: dispatch must still run the listing, or an
       application could hide the one command that says what the others are. */
    feed("help");
    CHECK(seen.who == NULL, "the listing ran, not the application's `help`");
}

/* THE BUILT-INS ARE NOT A DEVICE FEATURE, which is what this pins. All four used to be compiled out
   on a host -- so a gateway console answered `unknown command 'vers'` about a question it could
   answer, and the precedence rule below could not be tested at all because the built-in table held
   nothing but its terminator. The platform-shaped half of each verb now lives in
   device/d_console_<platform>.h and the table is the same everywhere. */
static void test_builtins_are_on_every_platform(void) {
    printf("\nthe built-in verbs exist here too, and beat an application of the same name\n");
    const char *const want[] = { "vers", "stat", "logl", "boot" };
    for (size_t w = 0; w < sizeof(want) / sizeof(want[0]); w++) {
        bool found = false;
        for (size_t i = 0; iotdata_node_con_builtin[i].name != NULL; i++)
            if (strcmp(iotdata_node_con_builtin[i].name, want[w]) == 0)
                found = true;
        CHECK(found, "the verb is in the built-in table on this platform");
    }

    /* app_cmds registers a `vers` of its own: the built-in has to win, or an application could
       quietly answer the question the fleet asks to identify it. */
    feed("vers");
    CHECK(seen.who == NULL, "the built-in ran, not the application's `vers`");

    /* `logl` is the one with a readable side effect, which makes it the proof that these verbs do
       something here rather than merely existing. */
    feed("logl debug");
    CHECK(platform_log_level_get() == PLATFORM_LOG_DEBUG, "logl moved the platform's log ceiling");
    feed("logl nosuchlevel");
    CHECK(platform_log_level_get() == PLATFORM_LOG_DEBUG, "and a level it cannot parse changes nothing");
    feed("logl info");
    CHECK(platform_log_level_get() == PLATFORM_LOG_INFO, "and it goes back");

    /* NOT COVERED, DELIBERATELY: `boot`. On a host it exits the process, which is the right answer
       and would also end this test run. */
}

/* ------------------------------------------------------------------------------------------- */

/* WHAT THIS IS FOR, and it is not tidiness. A handler used to reach for hw_time_ms() itself, and
   on a relay that cost an afternoon: the dispatch runs after the radio work, so its own reading is
   LATER than the now_ms the pass is using, and `content insert` stamped its deadline a few
   milliseconds ahead of the tick that was to enforce it. now_ms - last_ms then underflows to about
   4.29e9, every timeout is instantly past, and the upload died in the pass that began it.
 *
 * So the one thing worth asserting is that the clock a handler sees is the clock the caller named,
 * exactly -- no rounding, no re-reading, no clock of its own. Nothing else can be checked here,
 * because a handler that reads its own would still pass every test about argv. */
static void test_the_handler_is_given_the_passs_clock(void) {
    printf("\na handler is handed the caller's clock exactly, and never reads one of its own\n");
    feed_at(0u, "alpha");
    CHECK(seen.now_ms == 0u, "zero is a clock like any other, and is passed through unaltered");
    feed_at(1234567u, "alpha");
    CHECK(seen.now_ms == 1234567u, "the value reaches the handler unchanged");
    feed_at(0xFFFFFFFFu, "beta");
    CHECK(seen.now_ms == 0xFFFFFFFFu, "and so does the last millisecond before the wrap");
}

int main(void) {
    printf("test_node_console\n");
    /* registers the application table; on a host this also marks the console open, and the greeting
       it prints is the only output this test does not suppress. */
    iotdata_node_console_init(app_cmds, sizeof(app_cmds) / sizeof(app_cmds[0]));
    test_dispatch();
    test_arguments();
    test_too_many_words();
    test_blank_and_unknown();
    test_help_is_not_overridable();
    test_builtins_are_on_every_platform();
    test_the_handler_is_given_the_passs_clock();

    /* FROM HERE ON STDIN IS A PIPE, which is what makes the tick, the line accumulator and the sink
       reachable. It is wired once and torn down at the end -- see the note on wire_stdin. */
    wire_stdin();
    iotdata_node_console_init(app_cmds, sizeof(app_cmds) / sizeof(app_cmds[0])); /* reopens the transport */
    test_line_accumulation();
    test_overlong_line();
    test_sink();
    test_boundaries();
    test_null();
    unwire_stdin();

    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
