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
static inline bool iotdata_node_diagnostics_console(__attribute__((unused)) const uint32_t now_ms, const int argc, char **const argv) {
    if (argc >= 2 && argv) {
        if (!strcmp(argv[1], "stat"))
            iotdata_node_diagnostics_stat();
        else if (!strcmp(argv[1], "flush")) {
            iotdata_node_diagnostics_flush();
            iotdata_node_diagnostics_stat();
        } else if (!strcmp(argv[1], "filter"))
            iotdata_node_diagnostics_filter(argc, argv);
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

#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP "stat | flush | filter [off|include|exclude|add <tag>|remove <tag>|clear] | panic (deliberate crash: does the staged pool survive one?)"

#else /* !IOTDATA_NODE_DIAGNOSTICS -- compiled out, but every call site still type-checks */

#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP ""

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
