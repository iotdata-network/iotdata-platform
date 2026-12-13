
#ifndef IOTDATA_NODE_CONSOLE_H
#define IOTDATA_NODE_CONSOLE_H

/*
 * iotdata_node_console.h — a small, generic console line: the verbs, and none of the wiring.
 *
 * Non-blocking and verb-based: a set of built-in consoles (help, vers, stat, logl, boot) plus any
 * consoles the app plugs in on top. Designed to be driven from a cooperative main loop — call
 * iotdata_node_console_tick() each pass; it drains whatever the console has and dispatches a full line.
 * Output is plain printf, over whatever the application already logs on, so records and status come
 * straight back the way they were asked for.
 *
 * Single-header: in ONE translation unit (the app's unity TU) define IOTDATA_NODE_CONSOLE_IMPLEMENTATION
 * before including; other TUs just include it for the declarations.
 *
 *   static void con_foo(iotdata_node_console_emit_fn emit, uint32_t now_ms, int argc, char **argv) { emit("foo!\n"); }
 *   static const iotdata_node_console_t app_cons[] = { { "foo", con_foo, "do the foo thing" } };
 *   iotdata_node_console_init(app_cons, sizeof app_cons / sizeof app_cons[0]);   // after boot
 *   ...
 *   for (;;) { ...; iotdata_node_console_tick(hw_time_ms()); }                     // non-blocking, each pass
 *
 * Pass (NULL, 0) for no app consoles. The cons array must live for the program's lifetime (static).
 *
 * THE LINE BELONGS TO THE PLATFORM, and so does each verb's platform-shaped half: see
 * device/d_console_<platform>.h, which the application includes beside its other d_ modules, and
 * which lists the ESP-IDF components a device build needs. The five verbs are the same everywhere --
 * they were ESP-only until the wiring moved out from under them, which made a gateway answer
 * `unknown command 'vers'` about a question it could answer.
 */

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stddef.h>
#include <assert.h>

#include "iotdata_node_sleep.h"

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

/* Command output is emitted as a pseudo log line "<TAG> (<ms>) <message>" — the same shape as an
 * ESP_LOG "<LEVEL> (<ms>) tag: msg" line — so a host monitor can grep/strip it by the leading level
 * letter (default 'C'), consistent with the I/W/E/D log lines it's interleaved with.
 */
#ifndef IOTDATA_NODE_CONSOLE_TAG
#define IOTDATA_NODE_CONSOLE_TAG "C"
#endif

#ifndef IOTDATA_NODE_CONSOLE_PREFIX
#define IOTDATA_NODE_CONSOLE_PREFIX() printf(IOTDATA_NODE_CONSOLE_TAG " (%u) ", (unsigned)console_stamp_ms()) /* the platform's own log clock */
#endif

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

typedef void (*iotdata_node_console_emit_fn)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* argv[0] is the console name.
 *
 * IT IS HANDED THE PASS'S CLOCK, AND MUST NOT READ ITS OWN. A handler that calls hw_time_ms()
 * itself gets a value LATER than the now_ms the rest of the pass is using -- the dispatch runs
 * after the radio work, so the two differ by however long that took. Hand such a stamp to anything
 * that then has a deadline checked against the pass clock and the unsigned difference underflows to
 * ~4.29e9, which clears every timeout at once. That is not a theoretical ordering: it is what made
 * `content insert` fail instantly on a relay, the insert stamped a few milliseconds ahead of the
 * tick that was to time it out. So the clock arrives as an argument, from the one read at the top
 * of the pass, and a handler that wants the time has no reason to look for it anywhere else. */
typedef void (*iotdata_node_console_fn)(iotdata_node_console_emit_fn emit, uint32_t now_ms, int argc, char **argv);

typedef struct {
    const char *name;           /* the verb typed at the console            */
    iotdata_node_console_fn fn; /* handler                              */
    const char *help;           /* one-line description for `help` (or NULL) */
} iotdata_node_console_t;

// ------------------------------------------------------------------------------------------------------------------------
// THE TWO SHAPES A MODULE'S CONSOLE SURFACE TAKES, and there are exactly two on purpose
//
// Each module that answers at a console puts its words in its own `iotdata_node_console_<x>.h`,
// never inside the module header -- the dependency is then a file you include or do not, rather
// than an ORDER you have to know. (`settings` was split out for that reason; `config` was not, until
// 2026-12-02, and its surface silently did not exist unless this header had been included before
// config.h's expansion pass.) The SYMBOLS inside are `<x>_console`, subject first, whatever the file
// is called: `iotdata_node_settings_console`, `..._config_console`, `..._report_console`,
// `..._diagnostics_console`, `..._content_console`.
//
//   A. THE MODULE OWNS THE VERB.  void <x>_console(emit, now_ms, argc, argv), registered by
//      dropping IOTDATA_NODE_<X>_CONSOLE_COMMAND into the application's table. It answers through
//      the `emit` it is handed. settings, config and report are these.
//
//   B. THE APPLICATION OWNS THE VERB AND CHAINS TO THE MODULE.  bool <x>_console(now_ms, argc,
//      argv) -- no emit, and the bool means "this was one of my words". No COMMAND macro, because
//      there is no verb for the module to claim. diagnostics and content are these, and the reason
//      is not style: `diag` and `content` are also CONTROL vocabulary, so half of each verb's words
//      reach the application's own command handler by the same route an MQTT request takes. A module
//      that claimed the whole verb would cut that half off. Such a module answers through its OWN
//      sink, which the application redirects to the console around the dispatch and restores after
//      (see the relay's cli_cmd_control, which redirects three of them).
//
// A NEW SURFACE PICKS B ONLY IF ITS WORDS SHARE A VERB WITH THE CONTROL VOCABULARY. Otherwise A,
// which is the one that cannot be forgotten: the table entry is the registration.
// ------------------------------------------------------------------------------------------------------------------------

// ------------------------------------------------------------------------------------------------------------------------
// A SINK TAKES THE BYTES AWAY FROM THE VERB TABLE
//
// A verb is a line, and a line here is at most IOTDATA_NODE_CONSOLE_LINE_MAX bytes -- plenty for a
// command and far too little for a transfer. Rather than size that buffer for the largest thing
// anyone might ever send, a verb that is about to be sent bulk data installs a SINK: while one is
// installed every byte goes straight to it, and the line buffer and the verb table are not involved
// at all. The sink brings its own buffer, sized for its own framing, and only where it is used.
//
// It takes BYTES and not lines deliberately. The console then needs to know nothing about how the
// transfer is framed -- base64 lines, hex, offsets, acks, none of it -- and whoever adds a second
// bulk verb does not come back here to change this file.
//
// IT SAYS WHEN IT IS DONE BY TAKING LESS THAN IT WAS OFFERED, which is also what a sink does with
// the last line of its transfer: it consumes to the end of the data it was promised and leaves the
// rest, so a command typed on the far side of a transfer is dispatched instead of swallowed.
// Returning 0 is therefore the ordinary way to finish.
//
// NOTHING HERE TIMES IT OUT. A sink that is never finished with would hold the console shut, so
// whatever installs one is responsible for clearing it -- which in practice means its own tick
// noticing that the transfer it belongs to has been abandoned. The console cannot know that.
// ------------------------------------------------------------------------------------------------------------------------

typedef size_t (*iotdata_node_console_sink_fn)(void *ctx, const uint32_t now_ms, const uint8_t *buf, size_t len);

void iotdata_node_console_sink_set(iotdata_node_console_sink_fn fn, void *ctx);
void iotdata_node_console_sink_clear(void);
bool iotdata_node_console_sink_active(void);

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

void iotdata_node_console_reply(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    IOTDATA_NODE_CONSOLE_PREFIX();
    (void)vprintf(fmt, ap);
    va_end(ap);
}

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

/*
 * THE RECEIVE RING, AND WHY IT IS FOUR TIMES A COMMAND LINE.
 *
 * This is the esp32 driver's buffer, and it is the real limit on how much can be written at the
 * console in one go -- not LINE_MAX above, which only bounds a typed command.
 *
 * IT IS NOT FLOW CONTROLLED, AND THIS WAS MEASURED NOT ASSUMED. USB-serial-JTAG looks as though it
 * should NAK a host that is ahead of the device, and it does not: what will not fit here is
 * dropped. At 256 bytes a single 261-byte line arrived short every time. At 1024 a burst of ten
 * such lines landed as four -- with logging off, so this is the receive path and not a device
 * blocked in printf. The symptom is a base64 line whose length is no longer a multiple of four,
 * which the decoder refuses; the transport lost the bytes and the layers above merely noticed.
 *
 * Two things follow, and a module that streams through a SINK needs both. One LINE must fit here
 * with margin, which is a build-time property and is asserted in iotdata_node_console_content.h.
 * And the host must be told how far ahead it may run, because no error check at the far end can
 * recover bytes that were never received -- which is why the upload has a credit window.
 *
 * 2 KB of RAM is nothing on a node with a quarter of a megabyte free, and it buys a window several
 * lines wide: one round trip per kilobyte and a half instead of one per line.
 */
#ifndef IOTDATA_NODE_CONSOLE_RX_BYTES
#define IOTDATA_NODE_CONSOLE_RX_BYTES 2048
#endif
#ifndef IOTDATA_NODE_CONSOLE_TX_BYTES
#define IOTDATA_NODE_CONSOLE_TX_BYTES 256
#endif
/* TWELVE WORDS, AND THE NUMBER IS SET BY THE LONGEST LEGAL COMMAND rather than chosen -- raised
   from eight on 2026-12-12, when it was found to be SHORTER than one. `diag drop txrx ranges
   ABCDEF chunk 7 every 3` is nine words; the tokeniser below truncated at eight, so the ninth was
   dropped, the selector lost its count, and the rule armed WRONG while reporting ARMED.
   WHOEVER ADDS A LONGER COMMAND MUST MOVE THIS. Four more pointers is thirty-two bytes on a node
   with a quarter of a megabyte free; a console that cannot accept its own grammar costs an
   afternoon. The overflow is also REFUSED now rather than truncated -- see the dispatch. */
#ifndef IOTDATA_NODE_CONSOLE_ARGC_MAX
#define IOTDATA_NODE_CONSOLE_ARGC_MAX 12
#endif
#ifndef IOTDATA_NODE_CONSOLE_LINE_MAX
#define IOTDATA_NODE_CONSOLE_LINE_MAX 128
#endif

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

static const iotdata_node_console_t *iotdata_node_con_app = NULL;
static size_t iotdata_node_con_app_n = 0;
static char iotdata_node_con_line[IOTDATA_NODE_CONSOLE_LINE_MAX];
static size_t iotdata_node_con_len = 0;
/* THIS LINE HAS ALREADY OVERFLOWED and is being swallowed to its newline.
 *
 * WITHOUT IT, "drop the overlong line" DROPPED ONLY THE FIRST 127 BYTES: the length was reset at
 * the limit and accumulation simply carried on, so the TAIL of the line was dispatched at the
 * newline as though it had been typed on its own. A command too long to hold therefore ran
 * something assembled from its own middle -- silently, and plausibly a real verb. Found by the
 * boundary tests, 2026-11-26. */
static bool iotdata_node_con_overlong = false;
static iotdata_node_console_sink_fn iotdata_node_con_sink = NULL;
static void *iotdata_node_con_sink_ctx = NULL;

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

/* THE IDENTITY THIS REPORTS IS THE ONE THE REST OF THE SYSTEM USES, which it did not used to be.
   It printed esp_app_desc_t and nothing else, and that descriptor answers a different question:
   project_name is the CMake project (iotdata_relay), version is a git describe (5b7555d-dirty), and
   date/time are deliberately BLANK under CONFIG_APP_REPRODUCIBLE_BUILD -- so a box running
   relay 0.9.10 reported `app=iotdata_relay vers=5b7555d-dirty built=`, with the release nowhere in
   it. An OTA blob is matched on app/semver/stamp (iotdata_node_content_ota.h) and the fleet reports
   VERSION over the air in the same grammar, so those are what "which version is this?" means.

   The first two lines are the boot banner's own, built by the same two calls, so what a reboot
   logged and what the console answers now cannot drift -- and after an update the one that matters
   is `firmware:`, which says which slot is running and whether it is still ON PROBATION.
   (Caps are the one thing the banner has and this does not: they live in the platform state, which
   is declared after this header. They are a build-time inventory, not an answer to this question.)

   iotdata_node_version.h and iotdata_node_firmware.h are both included ahead of this file by
   iotdata_node_platform.h -- the same arrangement iotdata_node_console_content.h relies on. */
static void iotdata_node_con_cmd_vers(const iotdata_node_console_emit_fn emit, __attribute__((unused)) const uint32_t now_ms, int argc, char **argv) {
    assert(emit);
#define _BUF_MAX(a, b) ((a) > (b) ? (a) : (b))
#define _BUF_SIZ       _BUF_MAX(_BUF_MAX(IOTDATA_NODE_VERSION_STR_MAX + 1, IOTDATA_NODE_FIRMWARE_STR_MAX + 1), IOTDATA_NODE_CONSOLE_LINE_MAX)
    char buf[_BUF_SIZ];
#undef _BUF_SIZ
#undef _BUF_MAX
    /* REFUSED RATHER THAN IGNORED (2026-11-26), which is the whole of the fix. This `vers` and the
     * CONTROL vocabulary's `vers` are two different commands that share a name: that one is a
     * REQUEST and carries a key list, this one is a human-readable summary of three facts. Typing
     * `vers serial` here used to print the full report, having silently dropped the word -- the
     * same failure shape the protocol keeps rejecting elsewhere (a scoped VERSION rule that was
     * accepted, stored, reported back and discarded at build time).
     *
     * AND IT IS NOT IMPLEMENTED HERE ON PURPOSE. A key selection exists to SAVE AIR -- that is the
     * entire reason to ask for one field instead of six -- and a console has no air. A person
     * standing at the device wants all of it, which is what this prints. So the honest answer to an
     * argument is to say it is not a thing here and name where it IS, not to grow a second
     * narrowing surface that nothing needs.
     * Found by the VERSION system suite, which asserted the two doors agree and was right to. */
    if (argc > 1)
        emit("vers: takes no arguments ('%s') -- a key selection is a REQUEST over the air, not a console view\n", argv[1]);
    else {
        emit("version: %s\n", iotdata_node_version_str(buf, IOTDATA_NODE_VERSION_STR_MAX + 1, NULL));
        emit("firmware: %s\n", iotdata_node_firmware_str(buf, IOTDATA_NODE_FIRMWARE_STR_MAX + 1));
        emit("platform: %s\n", console_platform_str(buf, IOTDATA_NODE_CONSOLE_LINE_MAX));
    }
}

// ------------------------------------------------------------------------------------------------------------------------

static void iotdata_node_con_cmd_stat(const iotdata_node_console_emit_fn emit, __attribute__((unused)) const uint32_t now_ms, __attribute__((unused)) int argc, __attribute__((unused)) char **argv) {
    /* The reason is the PROTOCOL's name for it, the same one STATUS reports over the air, rather
       than a second vocabulary for the same fact at the console. */
    assert(emit);
    emit("uptime=%us reset=%s\n", (unsigned)(hw_time_ms() / 1000), iotdata_node_tlv_status_reason_str(iotdata_node_reason_reset()));
    uint32_t heap_free = 0, heap_min = 0, heap_largest = 0;
    if (console_heap(&heap_free, &heap_min, &heap_largest))
        emit("heap: free=%u min=%u largest=%u\n", (unsigned)heap_free, (unsigned)heap_min, (unsigned)heap_largest);
    else
        emit("heap: not reported on this platform\n");
}

// ------------------------------------------------------------------------------------------------------------------------

/*
 * THE CONSOLE LOCK -- HOLD A SLEEPY NODE AWAKE SO A PERSON CAN FINISH A SENTENCE.
 *
 * WHY IT EXISTS (agreed with Matt 2026-11-26, built 2026-12-10). A duty-cycled node brings its
 * console up only after an EXTERNAL reset and polls it for IOTDATA_CONSOLE_STARTUP_MS -- two
 * seconds -- and after that only inside a receive window. That is enough to ask ONE question, which
 * is why the lab's `_console` resets the board for every single command. It is not enough to
 * configure anything: a sequence of `conf` writes, or reading `diag stat` and then acting on it,
 * needs the node to still be there for the second command. The lock is how you say "stay".
 *
 * IT EXPIRES, AND THAT IS THE WHOLE SAFETY ARGUMENT. A sensor held awake indefinitely is a flat
 * battery and, on a solar node, a dead node by morning -- so there is no indefinite form. The
 * ceiling is IOTDATA_CONSOLE_LOCK_MAX_S and a value above it is CLAMPED rather than refused, for
 * the same reason the content codec clamps maxframes: a ceiling too generous to state is a request
 * to be held as long as possible, not an error. `lock 0` releases immediately.
 *
 * NO `held` FLAG BESIDE THE DEADLINE, BECAUSE TICK 0 IS NOT AN INSTANT. The 24.855-day wrap means a
 * zeroed deadline cannot mean "not locked" -- it is a real instant the clock passes through. So the
 * state is a boolean AND a deadline, and the boolean is what "not locked" means.
 *
 * IT IS THE PLATFORM'S STATE AND THE APP'S DECISION. This header owns the lock and the verb; what
 * an application does about it is the application's business, because only it knows what sleeping
 * means for it. An always-on node can ignore the lock entirely and nothing here changes.
 */
/* AN HOUR, AND IT IS A SAFETY MECHANISM RATHER THAN A CAPABILITY. Matt, 2026-12-10: a hold should
   last "for the life of the device or until we remove it ... and maybe we put a safety mechanism in
   there that it automatically disables after 1hr". So there is deliberately NO indefinite form. The
   ceiling went from 5 minutes to an hour because a real holder needs it -- a concurrent content
   transfer across several objects at 2400bps is tens of minutes of air, and a hold that expires
   mid-transfer strands the thing it was taken for -- but it stays FINITE because the failure mode
   is a solar sensor that never sleeps again and flattens its battery in the field.
   THREE INDEPENDENT NETS, no one of which is trusted alone:
     - this ceiling, which bounds the worst case even if a caller asks for a year
     - the predicate shape (iotdata_node_sleep.h): a crashed holder stops objecting, where a FLAG
       would have had to be cleared by whatever just died
     - RAM state: a reset releases the hold, and on a sensor a reset is how the console is reached
       anyway, so the act of taking a new lock clears any stale one */
#ifndef IOTDATA_CONSOLE_LOCK_MAX_S
#define IOTDATA_CONSOLE_LOCK_MAX_S 3600u
#endif
#ifndef IOTDATA_CONSOLE_LOCK_DEFAULT_S
#define IOTDATA_CONSOLE_LOCK_DEFAULT_S 60u
#endif

static bool _iotdata_node_console_lock_held = false;
static uint32_t _iotdata_node_console_lock_until_ms = 0u;

/* IS THE CONSOLE HELD OPEN? Asked by an application before it sleeps. Also RELEASES the lock the
   moment it has expired, so the answer and the state never disagree -- a caller that only ever asks
   this question is enough to keep the lock honest, with no tick of its own to forget to call. */
static inline bool iotdata_node_console_locked(const uint32_t now_ms) {
    if (!_iotdata_node_console_lock_held)
        return false;
    if ((int32_t)(_iotdata_node_console_lock_until_ms - now_ms) <= 0) {
        _iotdata_node_console_lock_held = false;
        return false;
    }
    return true;
}

static inline uint32_t iotdata_node_console_lock_remaining_s(const uint32_t now_ms) {
    return iotdata_node_console_locked(now_ms) ? ((_iotdata_node_console_lock_until_ms - now_ms) + 999u) / 1000u : 0u;
}

/* THE CONSOLE'S ANSWER TO "may I sleep?", and the only thing that ties the lock to sleeping. The
   sleep path does not know this function exists -- it asks iotdata_node_sleep_inhibited() and this
   is one of the voices that may say no. A second reason (a transfer in flight, an image being
   written) is another function of this shape and no edit to the sleep path at all. */
static bool iotdata_node_console_sleep_inhibit(const uint32_t now_ms, const char **const why) {
    if (!iotdata_node_console_locked(now_ms))
        return false;
    *why = "console lock";
    return true;
}

static void iotdata_node_con_cmd_lock(const iotdata_node_console_emit_fn emit, const uint32_t now_ms, int argc, char **argv) {
    assert(emit);
    if (argc < 2) {
        if (iotdata_node_console_locked(now_ms))
            emit("lock = held, %" PRIu32 "s remaining (max %us)\n", iotdata_node_console_lock_remaining_s(now_ms), (unsigned)IOTDATA_CONSOLE_LOCK_MAX_S);
        else
            emit("lock = released (lock <seconds>, up to %us; default %us)\n", (unsigned)IOTDATA_CONSOLE_LOCK_MAX_S, (unsigned)IOTDATA_CONSOLE_LOCK_DEFAULT_S);
        return;
    }
    char *end = NULL;
    const unsigned long want = strtoul(argv[1], &end, 10);
    if (end == argv[1] || (end != NULL && *end != '\0')) {
        emit("lock: <seconds>, 0 to release, up to %us\n", (unsigned)IOTDATA_CONSOLE_LOCK_MAX_S);
        return;
    }
    if (want == 0u) {
        _iotdata_node_console_lock_held = false;
        emit("lock = released\n");
        return;
    }
    const uint32_t secs = (want > (unsigned long)IOTDATA_CONSOLE_LOCK_MAX_S) ? (uint32_t)IOTDATA_CONSOLE_LOCK_MAX_S : (uint32_t)want;
    _iotdata_node_console_lock_until_ms = now_ms + secs * 1000u;
    _iotdata_node_console_lock_held = true;
    emit("lock = held, %" PRIu32 "s%s\n", secs, (secs != (uint32_t)want) ? " (clamped to the ceiling)" : "");
}

static void iotdata_node_con_cmd_logl(const iotdata_node_console_emit_fn emit, __attribute__((unused)) const uint32_t now_ms, int argc, char **argv) {
    assert(emit);
    if (argc < 2) {
        emit("log level = %s\n", console_log_level_name(platform_log_level_get()));
    } else {
        platform_log_level_t lvl;
        if (!console_log_level_parse(argv[1], &lvl))
            emit("logl: unknown level '%s' (none|error|warn|info|debug|verbose | 0..5)\n", argv[1]);
        else {
            /* A CEILING, NOT A FLOOR: a build that compiled a level out stays quiet however high this goes
               (CONFIG_LOG_MAXIMUM_LEVEL on a device), so the answer is read back rather than assumed. */
            platform_log_level_set(lvl);
            emit("log level = %s\n", console_log_level_name(platform_log_level_get()));
        }
    }
}

// ------------------------------------------------------------------------------------------------------------------------

static void iotdata_node_con_cmd_boot(const iotdata_node_console_emit_fn emit, __attribute__((unused)) const uint32_t now_ms, __attribute__((unused)) int argc, __attribute__((unused)) char **argv) {
    assert(emit);
    emit("rebooting\n");
    console_restart(); /* never returns: a reset on a device, an exit on a host */
}

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

static const iotdata_node_console_t iotdata_node_con_builtin[] = {
    { "vers", iotdata_node_con_cmd_vers, "device firmware / platform / build version" },
    { "stat", iotdata_node_con_cmd_stat, "device uptime, reset reason, heap" },
    { "logl", iotdata_node_con_cmd_logl, "device loglevel — 'logl' shows, 'logl <lvl>' sets" },
    { "lock", iotdata_node_con_cmd_lock, "hold a sleepy node awake for the console — 'lock <seconds>', 'lock 0' releases" },
    { "boot", iotdata_node_con_cmd_boot, "device restart" },
    { NULL, NULL, NULL },
};
/* Walked to the NULL rather than by a count: on a host every built-in above is compiled out, and
   `i < 0` on a size_t is a warning as well as a pointless loop. */

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

static void iotdata_node_con_cmd_help(const iotdata_node_console_emit_fn emit) {
    assert(emit);
    emit("commands:\n");
    emit("  %-8s %s\n", "help", "list commands");
    for (size_t i = 0; iotdata_node_con_builtin[i].name; i++)
        emit("  %-8s %s\n", iotdata_node_con_builtin[i].name, iotdata_node_con_builtin[i].help ? iotdata_node_con_builtin[i].help : "");
    /* A NAMELESS ENTRY IS NOT LISTED, rather than listed as "(null)" -- which is what printf did
       with it, and which is undefined behaviour that glibc happens to survive. */
    for (size_t i = 0; iotdata_node_con_app && i < iotdata_node_con_app_n; i++)
        if (iotdata_node_con_app[i].name)
            emit("  %-8s %s\n", iotdata_node_con_app[i].name, iotdata_node_con_app[i].help ? iotdata_node_con_app[i].help : "");
}

// ------------------------------------------------------------------------------------------------------------------------

/* THE DIAGNOSTICS SEAM -- no-opped here, defined by iotdata_node_diagnostics_node.h when an app
   includes that BEFORE this header. See it for why this is a macro and not a function pointer. */
#ifndef IOTDATA_NODE_DIAG_CONSOLE
#define IOTDATA_NODE_DIAG_CONSOLE(...) ((void)0)
#define _IOTDATA_NODE_DIAG_DEFAULTED   1
#endif

/* A NULL LINE IS NOT A BLANK LINE, and the difference is not academic: strtok(NULL, ...) as a FIRST
   call resumes whatever was tokenised last, so this would re-run a stale command rather than
   nothing at all -- and on a fresh process it faults. */
static void iotdata_node_console_dispatch(const uint32_t now_ms, char *const line) {
    if (line) {
        char *argv[IOTDATA_NODE_CONSOLE_ARGC_MAX];
        int argc = 0;
        char *tok = strtok(line, " \t");
        for (; tok && argc < IOTDATA_NODE_CONSOLE_ARGC_MAX; tok = strtok(NULL, " \t"))
            argv[argc++] = tok;
        if (argc == 0)
            return;
        /* A LINE WITH MORE WORDS THAN WE CAN HOLD IS REFUSED, NOT TRUNCATED (2026-12-12). This used
         * to drop the tail silently, which does not fail -- it executes a DIFFERENT command from
         * the one that was typed, and the words a grammar puts last are its optional ones, which is
         * where the parts most likely to be wrong live. It cost a wrong drop rule that reported
         * itself ARMED: the ninth word went, the selector lost its count, and the orphaned selector
         * word was then read as a content id (`every` is 0xE to strtoul, every character of it a
         * hex digit).
         *
         * A CONSOLE MAY REFUSE; IT MAY NOT QUIETLY REWRITE. The same rule as the overflowing LINE
         * above, which is swallowed to its newline and said out loud rather than executed in part.
         * `tok` non-NULL here means strtok had more to give and the array was full. */
        if (tok != NULL) {
            iotdata_node_console_reply("too many words (max %d) -- nothing was run, because a command with its tail cut off is a different command\n", (int)IOTDATA_NODE_CONSOLE_ARGC_MAX);
            return;
        }
        if (!strcmp(argv[0], "help")) {
            IOTDATA_NODE_DIAG_CONSOLE("help", argc - 1, 0, IOTDATA_NODE_BB_NDC_RAN);
            iotdata_node_con_cmd_help(iotdata_node_console_reply);
            return;
        }
        for (size_t i = 0; iotdata_node_con_builtin[i].name; i++) /* built-ins win a name clash */
            if (!strcmp(argv[0], iotdata_node_con_builtin[i].name)) {
                /* RECORDED BEFORE IT RUNS, and that is deliberate: a verb that reboots the node, or
                   that faults, is one the log has to have seen. The handler's own records follow
                   this one, so a command with nothing after it is a command that did not return. */
                IOTDATA_NODE_DIAG_CONSOLE(argv[0], argc - 1, 0, IOTDATA_NODE_BB_NDC_RAN);
                iotdata_node_con_builtin[i].fn(iotdata_node_console_reply, now_ms, argc, argv);
                return;
            }
        /* AN ENTRY WITH NO NAME OR NO HANDLER IS SKIPPED, not dereferenced -- it reads as a verb that
         * is simply not there, which is what it is.
         *
         * THE TWO TABLES HERE USE DIFFERENT CONVENTIONS, which is why this needs saying: the built-ins
         * above are NULL-TERMINATED and walked to the terminator, the application's is COUNTED. So a
         * caller who hands over a NULL-terminated table with a count that includes the terminator is
         * making an easy mistake, and until 2026-11-26 it was a SEGFAULT -- not at startup, but on the
         * first unrecognised verb anybody typed, because that is the only path that reaches the
         * comparison. A console that crashes the node on a typo is a bad console. */
        for (size_t i = 0; iotdata_node_con_app && i < iotdata_node_con_app_n; i++)
            if (iotdata_node_con_app[i].name && iotdata_node_con_app[i].fn && !strcmp(argv[0], iotdata_node_con_app[i].name)) {
                IOTDATA_NODE_DIAG_CONSOLE(argv[0], argc - 1, 0, IOTDATA_NODE_BB_NDC_RAN);
                iotdata_node_con_app[i].fn(iotdata_node_console_reply, now_ms, argc, argv);
                return;
            }
        /* AND THE TYPOS, which are worth as much as the commands: a console nobody could drive is
           indistinguishable from a node that ignored its operator, and this is the record that
           tells them apart. */
        IOTDATA_NODE_DIAG_CONSOLE(argv[0], argc - 1, 0, IOTDATA_NODE_BB_NDC_UNKNOWN);
        iotdata_node_console_reply("unknown command '%s' (try 'help')\n", argv[0]);
    }
}

// ------------------------------------------------------------------------------------------------------------------------

/* A VERB REGISTERED TWICE IS A COMMAND THAT CANNOT BE TYPED, and it is silent: the dispatch takes
 * the FIRST match, so the second entry compiles, links, shows up in `help` and never runs. The
 * relay had two `node` verbs for weeks -- its control tables and the protocol settings -- and the
 * settings console was unreachable on the one device in the fleet that has a console. Nothing said
 * so; it was found by typing it on the bench.
 *
 * COMPLAINED ABOUT RATHER THAN REFUSED, because a console that will not start is worse than one
 * with a shadowed verb, and the complaint goes to the console itself, which is where somebody is
 * looking. Built-ins are checked too: they win a clash, so an app verb that collides with one is
 * dead in exactly the same way. */
static void _iotdata_node_console_check_unique(void) {
    for (size_t i = 0; iotdata_node_con_app && i < iotdata_node_con_app_n; i++) {
        const char *const name = iotdata_node_con_app[i].name;
        if (name) {
            if (!iotdata_node_con_app[i].fn)
                iotdata_node_console_reply("iotdata-console: '%s' has NO HANDLER and will read as an unknown command\n", name);
            for (size_t k = 0; iotdata_node_con_builtin[k].name; k++)
                if (!strcmp(name, iotdata_node_con_builtin[k].name))
                    iotdata_node_console_reply("iotdata-console: '%s' is a built-in verb and SHADOWS the one just registered\n", name);
            for (size_t k = 0; k < i; k++)
                if (iotdata_node_con_app[k].name && !strcmp(name, iotdata_node_con_app[k].name))
                    iotdata_node_console_reply("iotdata-console: '%s' is registered twice -- the SECOND one can never be typed\n", name);
        } else
            iotdata_node_console_reply("iotdata-console: entry %u has NO NAME and can never be typed -- is the count including a NULL terminator?\n", (unsigned)i);
    }
}

void iotdata_node_console_init(const iotdata_node_console_t *cons, size_t count) {
    /* REGISTERED HERE so that any app with a console gets the lock honoured without remembering to
       wire it -- the same argument as the console table macros. An app that never sleeps simply
       never asks the question, and nothing happens. */
    iotdata_node_sleep_inhibit_register(iotdata_node_console_sleep_inhibit);
    iotdata_node_con_app = cons;
    iotdata_node_con_app_n = iotdata_node_con_app ? count : 0u;
    iotdata_node_con_len = 0;
    iotdata_node_con_overlong = false;
    (void)console_line_begin(IOTDATA_NODE_CONSOLE_RX_BYTES, IOTDATA_NODE_CONSOLE_TX_BYTES);
    iotdata_node_console_reply("iotdata-console: ready (try 'help')\n");
    _iotdata_node_console_check_unique();
}

// ------------------------------------------------------------------------------------------------------------------------

/* Whatever is waiting, up to `max`, or 0 if nothing is. NEVER BLOCKS on either platform, because
   this is called from the middle of a main loop that has a radio to service.
 *
 * A RUN AND NOT A BYTE, because a sink handed 200 KB one byte at a time through a function pointer
 * is doing a quarter of a million calls to copy a buffer it could have been given whole. The line
 * path walks the run itself, which costs it nothing. */
static size_t iotdata_node_con_read(uint8_t *const buf, const size_t max) {
    return console_line_read(buf, max);
}

// ------------------------------------------------------------------------------------------------------------------------

void iotdata_node_console_sink_set(const iotdata_node_console_sink_fn fn, void *const ctx) {
    iotdata_node_con_sink = fn;
    iotdata_node_con_sink_ctx = ctx;
    iotdata_node_con_len = 0; /* a part-typed line is not part of the transfer */
    iotdata_node_con_overlong = false;
}

void iotdata_node_console_sink_clear(void) {
    iotdata_node_con_sink = NULL;
    iotdata_node_con_sink_ctx = NULL;
}

bool iotdata_node_console_sink_active(void) {
    return iotdata_node_con_sink != NULL;
}

// ------------------------------------------------------------------------------------------------------------------------

/* The sink is re-checked every byte rather than once per run, because both transitions happen in
   the middle of one: a verb installs a sink and the data follows it in the same USB packet, and a
   sink finishes and leaves the next command behind it in the same buffer. */
void iotdata_node_console_tick(const uint32_t now_ms) {
    uint8_t chunk[IOTDATA_NODE_CONSOLE_LINE_MAX];
    size_t n;
    while ((n = iotdata_node_con_read(chunk, sizeof(chunk))) > 0) {
        for (size_t i = 0; i < n;)
            if (iotdata_node_con_sink) {
                const size_t avail = n - i;
                size_t took = iotdata_node_con_sink(iotdata_node_con_sink_ctx, now_ms, chunk + i, avail);
                if (took > avail)
                    took = avail; /* a sink cannot have taken more than it was shown */
                i += took;
                if (took < avail)
                    iotdata_node_console_sink_clear(); /* less than it was offered: finished */
            } else {
                const char c = (char)chunk[i++];
                if (c == '\r') {
                    //
                } else if (c == '\n') {
                    /* AN OVERLONG LINE IS DISCARDED WHOLE, at its newline, and not quietly
                       half-executed -- see the note on the flag below. */
                    if (iotdata_node_con_overlong) {
                        iotdata_node_con_overlong = false;
                        iotdata_node_con_len = 0;
                        iotdata_node_console_reply("line too long (max %u) -- ignored\n", (unsigned)(sizeof(iotdata_node_con_line) - 1u));
                    } else {
                        iotdata_node_con_line[iotdata_node_con_len] = '\0';
                        iotdata_node_con_len = 0; /* cleared BEFORE the dispatch, which may install a sink */
                        iotdata_node_console_dispatch(now_ms, iotdata_node_con_line);
                    }
                } else if (iotdata_node_con_overlong) {
                    /* already past the limit: swallow the rest of the line without growing */
                } else if (iotdata_node_con_len < sizeof(iotdata_node_con_line) - 1)
                    iotdata_node_con_line[iotdata_node_con_len++] = c;
                else
                    iotdata_node_con_overlong = true;
            }
        if (n < sizeof(chunk))
            break; /* a short read is everything there was */
    }
}

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONSOLE_H */
