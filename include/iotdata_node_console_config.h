#ifndef IOTDATA_NODE_CONSOLE_CONFIG_H
#define IOTDATA_NODE_CONSOLE_CONFIG_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_console_config.h - the config rows' console words: `conf [<name|id> [<value>]]`.
//
// Split out of iotdata_node_config.h on 2026-12-02 to sit beside its settings, content and
// diagnostics twins. The same split, for the same reason, that iotdata_node_console_settings.h
// records -- and config.h was the one that never got it.
//
// WHY IT MATTERED HERE MORE THAN THERE. config.h is a TWO-PASS header: lines up to the types guard
// compile once, and everything after is an expansion that runs on the pass where the application's
// own IOTDATA_NODE_CONFIG_ENTRIES table is in scope (guarded once by IOTDATA_NODE_CONFIG_EXPANDED).
// This console block sat inside that expansion behind `#ifdef IOTDATA_NODE_CONSOLE_H`, so it
// materialised only if the console header had been included BEFORE that pass -- an ordering rule
// nothing enforced and nothing reported. And the platform umbrella includes config.h BEFORE
// console.h, deliberately, so the surface never appeared on the umbrella's pass at all: it appeared
// on the application's own second include, or not at all, and "not at all" compiles silently into a
// node with no `conf` verb.
//
// AND IT MADE TWO UNIT SUITES LIE ABOUT THEIR DEPENDENCIES. test_node_config_console.c and
// test_node_config_string.c both `#define IOTDATA_NODE_CONSOLE_H` themselves and carry their own
// copy of the emit typedef, because that was the only way to get this block without the real console
// header. The copy is a second declaration of a platform type in a test -- the shape that rots the
// day the real one changes -- and removing the need for it is half the point of this file.
//
// WHAT IT STILL DEPENDS ON, STATED RATHER THAN RESOLVED, which is this tree's policy: no node header
// includes another one, so the application's include list is the build's manifest. This header needs
// (1) iotdata_node_console.h, for the emit signature, (2) the EXPANDED config table --
// iotdata_node_config_table and IOTDATA_NODE_CFG_COUNT -- so it must come after the application's
// own `#include "iotdata_node_config.h"`, and (3) datastore_t. That third dependency is why the
// platform umbrella does NOT include this file: on the umbrella's pass there is no table yet.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_CONSOLE_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE CONSOLE
//
// A node with no console compiles none of it -- the #ifdef above, which is the original intent and
// stays true. What is gone is the ORDER you had to know: this is a file you either include or do not.
//
// THE CONSOLE RESOLVES NAMES, and it is the only part of the system that should. It has the table
// compiled in, it is sitting in front of a person, and it cannot go stale relative to the firmware
// because it IS the firmware. The gateway deliberately resolves nothing and relays ids, which is
// what keeps it free of a name table it would have to hold in step with every build in the fleet.
// The two are the same rule, not two: resolution goes as close to the human as it will go.
//
// A console write is a LOCAL one, so FLAG_LOCAL rows are settable here and only here.
//
//     conf                    every row, with its value
//     conf <name|id>          one row, with its bounds and flags
//     conf <name|id> <value>  set it, then print what is now true
// -----------------------------------------------------------------------------------------------------------------------------------------

static datastore_t *_iotdata_node_config_console_ds = NULL;

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_config_console_attach(datastore_t *const ds) {
    _iotdata_node_config_console_ds = ds;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void _iotdata_node_config_show(const iotdata_node_console_emit_fn emit, const int i, const bool detail) {
    const iotdata_node_config_row_t *const row = &iotdata_node_config_table[i];
    char val[32];
    _iotdata_node_config_fmt(row, &_iotdata_node_config_value[i], val, sizeof(val));
    if (detail) {
        char lo[32], hi[32];
        emit("%s = %s\n", row->name, val);
        if (row->help)
            emit("  %s\n", row->help);
        if (row->type == IOTDATA_NODE_CONFIG_TYPE_STRING)
            emit("  id=0x%02X type=%s length=%u..%u (%u byte slot)\n", (unsigned)row->id, _iotdata_node_config_type_name(row->type), (unsigned)row->min.u, (unsigned)row->max.u, (unsigned)row->max.u + 1u);
        else
            emit("  id=0x%02X type=%s range=%s..%s\n", (unsigned)row->id, _iotdata_node_config_type_name(row->type), _iotdata_node_config_fmt(row, &row->min, lo, sizeof(lo)), _iotdata_node_config_fmt(row, &row->max, hi, sizeof(hi)));
        emit("  %s%s%s%s%s\n", (row->flags & IOTDATA_NODE_CONFIG_FLAG_READONLY) ? "read-only " : "", (row->flags & IOTDATA_NODE_CONFIG_FLAG_LOCAL) ? "local-only " : "",
             (row->flags & IOTDATA_NODE_CONFIG_FLAG_STARTUP) ? "command-line-only " : "", (row->flags & IOTDATA_NODE_CONFIG_FLAG_REBOOT) ? "reboot-required " : "", row->flags == 0 ? "effective-immediately" : "");
        /* on its own line, and in words: a pin is about THIS INVOCATION, not about the row, and the
           way out of it is an instruction rather than a property */
        if (_iotdata_node_config_pinned[i])
            emit("  PINNED on the command line -- restart without that argument to change it\n");
    } else
        emit("  %-32s = %-12s [0x%02X %s%s%s%s%s]\n", row->name, val, (unsigned)row->id, _iotdata_node_config_type_name(row->type), (row->flags & IOTDATA_NODE_CONFIG_FLAG_READONLY) ? " ro" : "",
             (row->flags & IOTDATA_NODE_CONFIG_FLAG_LOCAL) ? " local" : "", (row->flags & IOTDATA_NODE_CONFIG_FLAG_REBOOT) ? " reboot" : "", _iotdata_node_config_pinned[i] ? " pinned" : "");
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* UNUSED IS NOT AN ERROR HERE: including the adapter and registering the command are separate decisions. */
__attribute__((unused)) static void iotdata_node_config_console(const iotdata_node_console_emit_fn emit, __attribute__((unused)) const uint32_t now_ms, const int argc, char **const argv) {
    if (argc < 2) {
        emit("config: %u entries%s\n", (unsigned)IOTDATA_NODE_CFG_COUNT, iotdata_node_config_persists(_iotdata_node_config_console_ds) ? "" : " (NOT PERSISTED: nowhere to write them)");
        for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++)
            _iotdata_node_config_show(emit, i, false);
    } else {
        const int i = iotdata_node_config_index_by_name(argv[1]);
        if (i < 0)
            emit("%s: no such entry (try `%s` with no argument)\n", argv[1], argv[0]);
        else {
            if (argc < 3)
                _iotdata_node_config_show(emit, i, true);
            else {
                iotdata_node_config_value_t v;
                /* THE UPDATE OPENS FIRST, so a BLOB has an arena to be decoded into -- its hex has
                   to land somewhere that lives until the commit, and that somewhere is the
                   transaction. Harmless for every other type, which still borrows argv. */
                iotdata_node_config_update_t u;
                iotdata_node_config_update_begin(&u, false);
                if (!_iotdata_node_config_parse_into(&iotdata_node_config_table[i], argv[2], &v, &u))
                    emit("%s: '%s' is not a %s\n", iotdata_node_config_table[i].name, argv[2], _iotdata_node_config_type_name(iotdata_node_config_table[i].type));
                else {
                    bool reboot = false;
                    if (!iotdata_node_config_update_stage(&u, iotdata_node_config_table[i].id, &v) || !iotdata_node_config_update_commit(&u, _iotdata_node_config_console_ds, &reboot)) {
                        const char *const why = iotdata_node_config_refusal(iotdata_node_config_table[i].id, false);
                        emit("%s: refused -- %s\n", iotdata_node_config_table[i].name, why ? why : "out of range, or a cross-entry rule");
                        _iotdata_node_config_show(emit, i, true); /* the response is the truth: say what it still is, and why */
                    } else {
                        _iotdata_node_config_show(emit, i, false);
                        if (reboot)
                            emit("  (requires restart)\n");
                        if (!iotdata_node_config_persists(_iotdata_node_config_console_ds))
                            emit("  (not persisted: this node has nowhere to write it)\n");
                    }
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_config_help(const iotdata_node_console_emit_fn emit, const char *const prog) {
    char dflt[64];
    emit("usage: %s [--<setting> <value>] ...\n\n", prog ? prog : "program");
    for (int i = 0; i < (int)IOTDATA_NODE_CFG_COUNT; i++) {
        const iotdata_node_config_row_t *const row = &iotdata_node_config_table[i];
        char opt[80];
        size_t at = 0;
        opt[at++] = '-';
        opt[at++] = '-';
        for (const char *p = row->name; *p != '\0' && at + 2u < sizeof(opt); p++)
            opt[at++] = (*p == '_') ? '-' : (char)(*p | 0x20);
        opt[at] = '\0';
        emit("  %-34s %s\n", opt, row->help ? row->help : "");
        emit("  %-34s   %s, default %s%s%s%s\n", "", _iotdata_node_config_type_name(row->type), _iotdata_node_config_fmt(row, &row->dflt, dflt, sizeof(dflt)), (row->flags & IOTDATA_NODE_CONFIG_FLAG_READONLY) ? ", read-only" : "",
             (row->flags & IOTDATA_NODE_CONFIG_FLAG_STARTUP) ? ", command line only" : "", (row->flags & IOTDATA_NODE_CONFIG_FLAG_REBOOT) ? ", needs a restart" : "");
    }
}

/* Drop this into the application's iotdata_node_console_t array. */
#define IOTDATA_NODE_CONFIG_CONSOLE_COMMAND { "conf", iotdata_node_config_console, "show or set configuration: conf [<name|id> [<value>]]" }

// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONSOLE_H */

#endif /* IOTDATA_NODE_CONSOLE_CONFIG_H */
