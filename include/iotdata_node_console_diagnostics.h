#ifndef IOTDATA_NODE_CONSOLE_DIAGNOSTICS_H
#define IOTDATA_NODE_CONSOLE_DIAGNOSTICS_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_console_diagnostics.h - the recorder's console words: `diag stat | flush | filter`.
//
// Split out of iotdata_node_diagnostics.h to sit beside its config and settings twins. Unlike those
// two it needs nothing from iotdata_node_console.h -- it takes a plain (argc, argv) and answers
// through the recorder's own _say -- so it has no ordering trap to fix. It is here for symmetry: all
// three console adapters in one place means the next person looks in one place.
//
// THE WORDS HERE HAVE NO WIRE EQUIVALENT, which is the whole basis for the split between this file
// and the CONTROL handler that stays behind. Status, a manual flush and the record filter exist only
// at a console; enable, disable, clear and dump are CONTROL vocabulary and reach the handler by the
// same route an MQTT request does, so they cannot drift from it.
//
// BOTH BRANCHES LIVE HERE, enabled and compiled-out, because every call site must still type-check
// when the recorder is off -- the same contract diagnostics.h keeps for the rest of its surface.
// -----------------------------------------------------------------------------------------------------------------------------------------

#if IOTDATA_NODE_DIAGNOSTICS

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE CONSOLE WORDS
//
// The recorder's words that have NO wire equivalent, and so cannot drift from one: its own status,
// a manual flush, and the record filter. Everything else an operator types -- enable, disable,
// clear, dump -- is in the CONTROL vocabulary and reaches the handler above by the same route an
// MQTT request does.
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_diagnostics_filter(const int argc, char **const argv) {
    if (_iotdata_node_diagnostics_ready) {
        blackbox_handle_t *const h = &_iotdata_node_diagnostics_handle;
        const char *const sub = (argc >= 3) ? argv[2] : "";
        if (argc < 3)
            ; /* no subcommand: just show where the filter stands */
        else if (!strcmp(sub, "off"))
            blackbox_filter_mode(h, BLACKBOX_FILTER_OFF);
        else if (!strcmp(sub, "include"))
            blackbox_filter_mode(h, BLACKBOX_FILTER_INCLUDE);
        else if (!strcmp(sub, "exclude"))
            blackbox_filter_mode(h, BLACKBOX_FILTER_EXCLUDE);
        else if (!strcmp(sub, "clear"))
            blackbox_filter_clear(h);
        else if (!strcmp(sub, "add") && argc >= 4)
            (void)blackbox_filter_add(h, argv[3]);
        else if (!strcmp(sub, "remove") && argc >= 4)
            blackbox_filter_remove(h, argv[3]);
        else {
            _iotdata_node_diagnostics_say("diag filter: off|include|exclude|add <tag>|remove <tag>|clear");
            return;
        }
        iotdata_node_diagnostics_stat(); /* echo the resulting state, whichever way we got here */
    } else
        _iotdata_node_diagnostics_say("diag: unavailable (recorder did not start)");
}

/* Returns whether this was a recorder word. `argv[0]` is the verb the console dispatched on. */
/*
 * RAW RADIO INJECTION, which is a MEASURING INSTRUMENT and not a feature.
 *
 * WHY IT EXISTS (2026-12-10). Content transfer was the first thing to send a node a frame that
 * filled one, and long frames arrived torn: 206 bytes delivered as 119 + 86, 174 as 119 + 54,
 * always at 119. Diagnosing that from CONTENT meant every measurement travelled through the frame
 * encoder, the TLV walk, the mesh layer, the store and the transfer module -- six places a byte
 * could go missing, and an afternoon spent eliminating them one at a time. Two theories (the read
 * gap, the UART ring) were plausible, documented, and WRONG, and each cost a build and a flash.
 *
 * This hands bytes straight to the radio and nothing else. The far end's driver logs what it read
 * before it decodes anything, so the pair of numbers -- what was written, what arrived -- is the
 * whole measurement, with no protocol in it. A size sweep then finds the ceiling in minutes
 * instead of inferring it from which objects happen to transfer.
 *
 * THE APP OWNS THE RADIO, so this is a callback. The platform cannot reach a transmitter and must
 * not pretend to: a node with no radio registers nothing and the verb says so.
 *
 * IT IS NOT A FRAME. The bytes are whatever was asked for, so the far end will usually fail to
 * decode them -- which is correct and is the point. The question being asked is "how many bytes
 * crossed", and a frame that decodes would answer a different and easier one.
 */
/* THE SEAM ITSELF NOW LIVES IN iotdata_node_diagnostics.h, because it has TWO doors and this
   header is only one of them: `diag send` at a console, and the DIAG_INJECT control action which a
   sensor can be asked over the air (it has no console to type at). A seam owned by one of its own
   callers is a seam the other cannot reach -- and the module is included before this file, so the
   control handler could not see it here at all. */

static inline void iotdata_node_diagnostics_send(const int argc, char **const argv) {
    uint8_t raw[IOTDATA_MAX_PACKET_SIZE];
    size_t len = 0;
    if (_iotdata_node_diagnostics_inject == NULL) {
        _iotdata_node_diagnostics_say("diag send: this node registered no transmitter");
        return;
    }
    if (argc >= 4 && !strcmp(argv[2], "raw")) {
        /* EXACT BYTES, for when the pattern matters -- a header to make the far end decode it, or a
           byte sequence a previous capture showed going wrong. */
        const char *h = argv[3];
        while (h[0] != '\0' && h[1] != '\0' && len < sizeof(raw)) {
            char byte[3] = { h[0], h[1], '\0' };
            char *end = NULL;
            const unsigned long v = strtoul(byte, &end, 16);
            if (end != byte + 2) {
                _iotdata_node_diagnostics_say("diag send raw: not hex");
                return;
            }
            raw[len++] = (uint8_t)v;
            h += 2;
        }
        if (len == 0u) {
            _iotdata_node_diagnostics_say("diag send raw: <hex> with no 0x and an even number of digits");
            return;
        }
    } else if (argc >= 3) {
        const unsigned long want = strtoul(argv[2], NULL, 10);
        if (want == 0u || want > sizeof(raw)) {
            _iotdata_node_diagnostics_say(snprintf_inline(_iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line), "diag send: 1..%u bytes", (unsigned)sizeof(raw)));
            return;
        }
        for (len = 0; len < (size_t)want; len++)
            raw[len] = _iotdata_node_diagnostics_fill(len);
    } else {
        _iotdata_node_diagnostics_say("diag send: <bytes> | raw <hex>");
        return;
    }
    const bool ok = _iotdata_node_diagnostics_inject(raw, len);
    _iotdata_node_diagnostics_say(
        snprintf_inline(_iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line), "diag send: %u byte(s) %s -- first=%02X last=%02X", (unsigned)len, ok ? "handed to the radio" : "REFUSED by the radio", raw[0], raw[len - 1]));
}

/* `diag drop` -- ARM, SHOW AND FORGET THE DELIBERATE-LOSS RULES (iotdata_node_drop.h).
 *
 * GUARDED ON THE MODULE'S OWN HEADER GUARD AND NOT ON A PLATFORM #if, which is the seam contract:
 * an app that includes iotdata_node_drop.h before this file gets the verb, and one that does not
 * still compiles. The include ORDER is the dependency, exactly as the gateway's header tiers work.
 *
 * AND IT LIVES ON THE RECORDER'S CONSOLE SURFACE, beside `send`, because Matt asked for it in that
 * shape -- which does mean the verb is absent from a build with the recorder compiled out. That is
 * the same bargain `diag send` already makes, and the module itself is unconditional, so the hooks
 * in an application compile either way and simply never fire. */
#ifdef IOTDATA_NODE_DROP_H
static inline void iotdata_node_diagnostics_drop(const int argc, char **const argv) {
    char line[160];
    /* BARE `diag drop` SHOWS WHAT IS ARMED AND WHAT IT HAS DONE. The counts are the point: a rule
       that never matched looks exactly like a system that recovered, so a suite has to be able to
       read `dropped` and not merely trust that the rule was there. */
    if (argc < 3) {
        unsigned shown = 0;
        for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++) {
            const char *const str = iotdata_node_drop_str(line, sizeof(line), i);
            if (str[0] != '\0') {
                _iotdata_node_diagnostics_say(str);
                shown++;
            }
        }
        if (shown == 0u)
            _iotdata_node_diagnostics_say("diag drop: nothing armed -- <rx|tx|txrx> <manifest|ranges|chunks|inventory|any> [<id>] [chunk <n>] [first|nth|every <n>]");
        return;
    }
    if (!strcmp(argv[2], "clear")) {
        iotdata_node_drop_clear();
        _iotdata_node_diagnostics_say("diag drop: cleared -- nothing is being dropped");
        return;
    }
    uint8_t dir = 0u;
    if (!strcmp(argv[2], "rx"))
        dir = IOTDATA_NODE_DROP_RX;
    else if (!strcmp(argv[2], "tx"))
        dir = IOTDATA_NODE_DROP_TX;
    else if (!strcmp(argv[2], "txrx") || !strcmp(argv[2], "rxtx"))
        dir = IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX;
    else {
        _iotdata_node_diagnostics_say("diag drop: first word is rx, tx or txrx");
        return;
    }
    /* THE KIND IS REQUIRED AND `any` MUST BE TYPED, rather than defaulting when it is left out. A
       rule that drops every content value in both directions is the most destructive thing this
       verb can arm, and it should not be what a half-finished command does. */
    uint8_t kind = (uint8_t)IOTDATA_NODE_DROP_KIND_ANY;
    if (argc < 4) {
        _iotdata_node_diagnostics_say("diag drop: say which -- manifest, ranges, chunks, inventory or any");
        return;
    }
    if (!strcmp(argv[3], "manifest"))
        kind = IOTDATA_CONTENT_MANIFEST;
    else if (!strcmp(argv[3], "ranges"))
        kind = IOTDATA_CONTENT_RANGES;
    else if (!strcmp(argv[3], "chunks"))
        kind = IOTDATA_CONTENT_CHUNKS;
    else if (!strcmp(argv[3], "inventory"))
        kind = IOTDATA_CONTENT_INVENTORY;
    else if (strcmp(argv[3], "any") != 0) {
        _iotdata_node_diagnostics_say("diag drop: say which -- manifest, ranges, chunks, inventory or any");
        return;
    }
    /* THE REST IS ORDER-FREE, because three optional arguments in a fixed order is a thing nobody
       remembers: a bare hex word is the content id, `chunk <n>` names a chunk the value must cover,
       and a selector word takes the count after it. */
    uint32_t id = 0u;
    int32_t chunk = IOTDATA_NODE_DROP_CHUNK_ANY;
    uint8_t sel = (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST;
    unsigned long n = 1u;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "chunk") && i + 1 < argc)
            chunk = (int32_t)strtol(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "first") && i + 1 < argc) {
            sel = (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST;
            n = strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "nth") && i + 1 < argc) {
            sel = (uint8_t)IOTDATA_NODE_DROP_SEL_NTH;
            n = strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "every") && i + 1 < argc) {
            sel = (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY;
            n = strtoul(argv[++i], NULL, 10);
        } else
            id = (uint32_t)strtoul(argv[i], NULL, 16); /* a bare word is the id, and it is HEX like every id a console prints */
    }
    if (n == 0u || n > 0xFFFFu) {
        _iotdata_node_diagnostics_say("diag drop: the count is 1..65535 -- a count of zero is a rule that cannot fire");
        return;
    }
    const int at = iotdata_node_drop_add(dir, kind, id, chunk, sel, (uint16_t)n);
    if (at < 0) {
        _iotdata_node_diagnostics_say(snprintf_inline(line, sizeof(line), "diag drop: REFUSED -- the table holds %u and they are all armed (diag drop clear)", (unsigned)IOTDATA_NODE_DROP_RULES_MAX));
        return;
    }
    _iotdata_node_diagnostics_say(iotdata_node_drop_str(line, sizeof(line), (unsigned)at));
    /* SAID OUT LOUD, because this is the one console verb that makes a healthy node look broken.
       Somebody debugging a transfer that will not finish needs the reason to be in the scrollback. */
    _iotdata_node_diagnostics_say("diag drop: ARMED -- this node will now discard content it did receive. Not persisted: a reboot or `diag drop clear` ends it");
}
#endif

static inline bool iotdata_node_diagnostics_console(__attribute__((unused)) const uint32_t now_ms, const int argc, char **const argv) {
    if (argc >= 2 && argv) {
        if (!strcmp(argv[1], "stat"))
            iotdata_node_diagnostics_stat();
        else if (!strcmp(argv[1], "flush")) {
            iotdata_node_diagnostics_flush();
            iotdata_node_diagnostics_stat();
        } else if (!strcmp(argv[1], "filter"))
            iotdata_node_diagnostics_filter(argc, argv);
        else if (!strcmp(argv[1], "send"))
            iotdata_node_diagnostics_send(argc, argv);
#ifdef IOTDATA_NODE_DROP_H
        else if (!strcmp(argv[1], "drop"))
            iotdata_node_diagnostics_drop(argc, argv);
#endif
        else if (!strcmp(argv[1], "panic")) {
            /* DELIBERATELY CRASH THIS NODE, which is a diagnostic and not a prank (I.12). The one
             * question the recorder could not answer about itself was whether a PANIC preserves the
             * staged RTC pool on real silicon: the module's docs promise it does, one measurement
             * said otherwise, and the host suite settled only that `memset(pool,0,...)` is a POWER
             * CYCLE rather than a panic. Nothing but a panic on the actual chip closes it.
             *
             * IT DOES NOT FLUSH FIRST, and that is the entire point -- flushing would persist the
             * records and prove nothing. What this verb exists to leave behind is a pool with
             * records STAGED and not yet written, so that `diag stat` after the reboot answers the
             * question: the same count and intact canaries means the RTC pool was adopted across a
             * panic; a lower count means it was not.
             *
             * SHOWN IN THE HELP RATHER THAN HIDDEN, which is Matt's call and the right one: this is
             * diagnostics control on a node whose console can already reset it, so concealing the
             * verb would buy no safety and cost the next person the knowledge that the measurement
             * is available. An operator who can type this can already reboot the node.
             *
             * `abort()` RATHER THAN A NULL DEREFERENCE OR assert(0): it is standard C, so this
             * header stays free of a platform #if (the seam contract), and on ESP-IDF it raises a
             * real panic with a backtrace and a coredump -- which is the artefact wanted, not just
             * the reboot. On a host build it aborts the process, which is correct for a verb that
             * only a console can reach. */
            _iotdata_node_diagnostics_say("diag panic: crashing NOW, deliberately -- staged records are NOT flushed first, so `diag stat` after the reboot is the measurement");
            /* AND NOTHING ELSE RUNS FIRST. The first draft called iotdata_node_diagnostics_tick()
               here to validate the canaries on the way out -- which would have FLUSHED, because
               tick flushes on its own schedule, destroying the very condition this verb exists to
               create. Say the line, then go. */
            abort();
        } else
            return false;
        return true;
    }
    return false;
}

#ifdef IOTDATA_NODE_DROP_H
#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP_DROP " | drop [<rx|tx|txrx> <manifest|ranges|chunks|inventory|any> [<id>] [chunk <n>] [first|nth|every <n>] | clear] (discard content ON PURPOSE, to test the recovery -- not persisted)"
#else
#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP_DROP ""
#endif

#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP \
    "stat | flush | filter [off|include|exclude|add <tag>|remove <tag>|clear] | send <bytes>|raw <hex> (bytes straight to the radio: what was written against what arrived) | panic (deliberate crash: does " \
    "the staged pool survive one?)" IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP_DROP

/* NO TABLE-ENTRY MACRO HERE, and the reason is a vocabulary collision worth recording rather than
   working around. `IOTDATA_NODE_DIAGNOSTICS_CONSOLE_COMMAND` is ALREADY TAKEN by
   iotdata_node_console_subject.h, where `diag` means "show the DIAGNOSTICS report" -- one console
   verb per node TLV, which is a deliberate scheme. The RECORDER's console (stat/flush/filter/send)
   is a different surface that happens to want the same word, and the relay gets both only because
   its app_console.h dispatches on argc by hand: `diag <sub>` to the recorder, bare `diag` to the
   report. Giving the template one entry that does the same is the right answer and needs the two
   surfaces composed, which is a decision about the vocabulary and not a thing to slip in here. */

#else /* !IOTDATA_NODE_DIAGNOSTICS -- compiled out, but every call site still type-checks */

#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP ""

/* AND THE INJECTOR SEAM EXISTS HERE TOO, for the reason the note below gives about `now_ms`: an app
   registers its transmitter unconditionally, so a build with the recorder off must still compile
   that call. It keeps the pointer and nothing reads it. */
typedef bool (*iotdata_node_diagnostics_inject_fn)(const uint8_t *raw, size_t len);
static inline void iotdata_node_diagnostics_inject_set(__attribute__((unused)) const iotdata_node_diagnostics_inject_fn fn) {
}

/* AND IT TAKES THE SAME ARGUMENTS AS THE ENABLED ONE, which it did NOT until 2026-12-02: this
   branch was missing `now_ms`, so the claim above -- that every call site type-checks with the
   recorder off -- was false in the one direction nobody compiled. The relay passes three arguments
   and only ever builds with the recorder ON; the unit suite passed two and, because its -D named a
   macro that does not exist, only ever built it OFF. Two call sites, two signatures, both green. */
static inline bool iotdata_node_diagnostics_console(__attribute__((unused)) const uint32_t now_ms, __attribute__((unused)) const int argc, __attribute__((unused)) char **const argv) {
    return false;
}

#endif /* IOTDATA_NODE_DIAGNOSTICS */

#endif /* IOTDATA_NODE_CONSOLE_DIAGNOSTICS_H */
