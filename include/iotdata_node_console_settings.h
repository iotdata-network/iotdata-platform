#ifndef IOTDATA_NODE_CONSOLE_SETTINGS_H
#define IOTDATA_NODE_CONSOLE_SETTINGS_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_console_settings.h - the `node` console command: show and set the node's settings.
//
// Split out of iotdata_node_settings.h because it needs TWO headers that header does not: the
// console's emit signature, and nothing else. Leaving it inside meant settings.h had to be included
// after iotdata_node_console.h or the command silently did not exist -- an ordering rule nothing
// enforced and nothing reported, which is exactly how it was found (an aggregating header put
// settings first, and `node` disappeared).
//
// Still wrapped in #ifdef IOTDATA_NODE_CONSOLE_H: a node with no console compiles none of it, which
// was the original intent and stays true. The difference is that now the dependency is a file you
// either include or do not, rather than an order you have to know.
//
// THE SETTINGS THEMSELVES ARE A HARD DEPENDENCY AND ARE NOT INCLUDED, so this header must still
// come after iotdata_node_settings.h. No node header in this tree includes another one -- the
// application's include list is the build's manifest, which is the same policy device/* follows --
// so the dependency is stated here instead of resolved here. (This block claimed the opposite until
// 2026-11-26. Checked rather than assumed: dropping the settings include from this module's own
// suite gives ninety-five errors, nine of them an unknown iotdata_node_settings_t, so the claim was
// false and the trap was real.)
//
// WHAT THE SPLIT DID REMOVE is the OTHER order, the one nothing reported. iotdata_node_console.h is
// deliberately not included either, but whether a console exists is now read from a file you include
// or do not -- the #ifdef below -- rather than from an order you had to know and nothing checked.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_CONSOLE_H

#include <assert.h>

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE CONSOLE
//
// `sett`, the twin of `conf`: same shape, same place, appearing by itself when a console exists.
// CONFIG is what the device can be set to; SETTINGS is what the PROTOCOL can be set to, and the two
// stay apart here for the same reason they stay apart on the wire.
//
// IT WAS `node`, AND THAT MADE IT UNREACHABLE. The relay registers its own `node` verb for the
// control vocabulary -- the stations and filters tables -- and the console resolves a verb by the
// FIRST match, so this command existed, compiled, and could not be typed on the one device that has
// a console. Found on the bench, not in review, by typing `node` and getting the tables. The names
// now match the control tool's, which abbreviates every TLV to four letters: vers, vari, ctrl,
// stat, conf, diag, cont -- and sett.
//
// IT SAYS WHAT THE DEFAULT WAS, which is the whole reason to have it. Every value here is stated --
// there is no "unset" to put a field back with -- so getting back to a default means knowing what
// the default is and writing it. That is a deliberate trade: a fleet of mixed builds does not share
// one default, so "revert" would mean something different on each node, whereas a value does not.
// The listing prints the current value and, where they differ, the one this build came up with.
//
// THE UNIT IS PART OF THE NAME, here exactly as in the file and on the command line: one
// vocabulary, and a change of unit breaks the spelling rather than passing silently.
//
//     sett                                            everything, with defaults where they differ
//     sett station [<id>]
//     sett report [<subject>]                         show one subject's rules, or every subject's
//     sett report <subject> <list>                    ASSIGN the whole list -- see the grammar in
//                                                     iotdata_node_settings.h; `never` is a value
//     sett report <subject> <trigger> <field> <val>   edit ONE field of ONE rule: period-m, scope
//                                                     or specific
//
// TWO WRITE FORMS AND NOT THREE. The list form is the one the wire and the config file use, and a
// read prints exactly what the list form takes, so a listing pastes back. The field form exists
// because an operator at a bench wants to move a window without retyping a schedule -- and it is
// GENERIC, over any rule of any subject, rather than the two hand-named `window-s` and `interval-m`
// shortcuts it replaces. Those were RECEIVE's rule under two other names, which is one vocabulary
// too many: `sett report receive on-period scope 30` says it, and the listing labels it window-s so
// the word is still there to find.
// -----------------------------------------------------------------------------------------------------------------------------------------

static iotdata_node_settings_t *_iotdata_node_settings_console = NULL;
static iotdata_node_state_t *_iotdata_node_settings_console_state = NULL;

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_settings_console_attach(iotdata_node_settings_t *const s, iotdata_node_state_t *const state) {
    _iotdata_node_settings_console = s;
    _iotdata_node_settings_console_state = state;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void _iotdata_node_settings_show_field(const iotdata_node_console_emit_fn emit, const char *const name, const unsigned value, const unsigned dflt, const char *const unit, const bool pinned) {
    assert(emit);
    const char *const nm = name ? name : "?";
    const char *const un = unit ? unit : "";
    if (pinned)
        emit("  %-14s %u%s PINNED on the command line%s\n", nm, value, un, (value == dflt) ? "" : " (default differs)");
    else if (value == dflt)
        emit("  %-14s %u%s\n", nm, value, un);
    else
        emit("  %-14s %u%s (default %u%s)\n", nm, value, un, dflt, un);
}

/* ONE EMIT IS ONE LINE, and that is the console's contract rather than a style: every call to the
 * reply function prefixes a pseudo-log tag, so a line assembled out of four emits comes out of a
 * device as "receive  on-period  C (20228)  period-m=360  C (20228)  window-s=5". Which is exactly
 * what it did, on the bench, having looked perfect in a host harness whose emit has no prefix --
 * the difference between the two is the prefix, so the harness could not have caught it.
 *
 * ONE RULE PER LINE, with the subject's name on the first only, so a multi-rule subject reads as
 * one thing. Built into a buffer and emitted whole. */
static inline void _iotdata_node_settings_show_report(const iotdata_node_console_emit_fn emit, const iotdata_node_settings_t *const s, const uint8_t subject) {
    assert(emit);
    const char *const name = iotdata_node_tlv_name(subject);
    if (!s)
        emit("  %-14s (no record: no settings)\n", name ? name : "?");
    else {
        const iotdata_node_settings_report_t *const r = iotdata_node_settings_report_find(s, subject);
        if (!r) /* only a subject the table has no room for -- seeding gives every other one a record */
            emit("  %-14s (no record: the schedule is full)\n", name ? name : "?");
        else {
            const uint8_t n = iotdata_node_settings_rule_count(s, subject);
            const char *const pinned = iotdata_node_settings_report_is_pinned(subject) ? "  PINNED" : "";
            /* NO RULES READS AS "never", which is an answer: the subject has a record and the record says
            it is not reported. An absent record would be the other thing, and the line above says so. */
            if (n == 0)
                emit("  %-14s never%s\n", name ? name : "?", pinned);
            else
                for (uint8_t i = 0; i < n; i++) {
                    const iotdata_node_settings_rule_t *const rule = iotdata_node_settings_rule_at(s, subject, i);
                    if (!rule)
                        break; /* cannot happen below rule_count, and the compiler is right to want it said */
                    char line[IOTDATA_NODE_CONSOLE_LINE_MAX] = { '\0' };
                    size_t at = 0;
                    at += (size_t)snprintf(line + at, sizeof(line) - at, "%-11s", iotdata_node_trigger_str(rule->trigger));
                    /* A FLOOR OF ZERO IS NOT A PERIOD and is left off: on an ON_CHANGE rule it means "as soon as
                    it happens", which `period-m=0` states less clearly than silence does. */
                    if (rule->period_m && at < sizeof(line))
                        at += (size_t)snprintf(line + at, sizeof(line) - at, " period-m=%-6u", (unsigned)rule->period_m);
                    /* scope and specific mean whatever the SUBJECT says they mean, so they are printed as the
                    numbers they are -- naming them here would be this file inventing a vocabulary it does
                    not own. The exception earns its words: RECEIVE's scope is a window in seconds. */
                    if (at < sizeof(line)) {
                        if (subject == IOTDATA_NODE_TLV_RECEIVE)
                            at += (size_t)snprintf(line + at, sizeof(line) - at, " window-s=%u", (unsigned)rule->scope);
                        else if (rule->scope || rule->specific)
                            at += (size_t)snprintf(line + at, sizeof(line) - at, " scope=0x%04X specific=0x%04X", (unsigned)rule->scope, (unsigned)rule->specific);
                    }
                    emit("  %-14s %s%s\n", (i == 0u) ? (name ? name : "?") : "", line, (i == 0u) ? pinned : "");
                }
        }
    }
}

/* THE FIELD OF A RULE BY NAME. The three a console may edit; the trigger is not one of them,
   because changing a rule's trigger makes it a different rule and the list form says that. */
#define _IOTDATA_NODE_SETTINGS_FIELD_PERIOD   0
#define _IOTDATA_NODE_SETTINGS_FIELD_SCOPE    1
#define _IOTDATA_NODE_SETTINGS_FIELD_SPECIFIC 2

static inline int _iotdata_node_settings_field(const char *const want) {
    if (_iotdata_node_settings_same(want, "period-m", false))
        return _IOTDATA_NODE_SETTINGS_FIELD_PERIOD;
    if (_iotdata_node_settings_same(want, "scope", false))
        return _IOTDATA_NODE_SETTINGS_FIELD_SCOPE;
    if (_iotdata_node_settings_same(want, "specific", false))
        return _IOTDATA_NODE_SETTINGS_FIELD_SPECIFIC;
    return -1;
}

/* argv[from..argc) joined back into one value. The shell split `on-period:360m, on-change:1m` on
   the space after the comma, and the grammar is one value rather than a word list, so it is put
   back together before the one parser there is sees it. The parser ignores spaces, so the join does
   not have to be exact -- but it does have to be bounded. */
static inline bool _iotdata_node_settings_join(char *const out, const size_t size, const int argc, char **const argv, const int from) {
    size_t n = 0;
    if (out && size > 0 && argv) {
        out[0] = '\0';
        for (int i = from; i < argc; i++)
            if (i > from && !_iotdata_node_settings_cat(out, size, &n, " "))
                return false;
            else if (!_iotdata_node_settings_cat(out, size, &n, argv[i]))
                return false;
    }
    return n > 0;
}

/* UNUSED IS NOT AN ERROR HERE: including the adapter and registering the command are separate
   decisions. A node with a console that does not offer this one still compiles it, and that is
   cheaper to allow than to make every application prove it wired the command up. */
__attribute__((unused)) static void iotdata_node_settings_console(const iotdata_node_console_emit_fn emit, const uint32_t now_ms, const int argc, char **const argv) {
    assert(emit);
    iotdata_node_settings_t *const s = _iotdata_node_settings_console;
    if (!s) {
        emit("sett: this node keeps no protocol settings\n");
        return;
    }
    /* AND THE WORDS HAVE TO EXIST TO BE READ. The console hands over its own argv, so this is
       unreachable from a live path; it is here because every word below is argv[k]. */
    if (argc > 0 && !argv) {
        emit("sett: malformed command (no arguments)\n");
        return;
    }
    const bool persists = iotdata_node_settings_persists(_iotdata_node_settings_console_state);

    if (argc < 2) {
        emit("sett: protocol settings%s\n", persists ? "" : " (NOT PERSISTED: nowhere to write them)");
        _iotdata_node_settings_show_field(emit, iotdata_node_settings_scalar_name(0), (unsigned)iotdata_node_settings_station(s), (unsigned)_iotdata_node_settings_default.station, "",
                                          iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION));
        /* THE WINDOW AND THE INTERVAL ARE NOT SCALARS ANY MORE: they are RECEIVE's own rule, and it
           is listed below with every other subject's. Saying them twice is what let them disagree. */
        emit("  reports:\n");
        for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT; t++)
            if (iotdata_node_tlv_is_reportable(t))
                _iotdata_node_settings_show_report(emit, s, t);
        return;
    }

    bool wrote = false;
    /* STATION IS THE ONLY SCALAR, and it is written through the key bridge like everything else, so
       the range check and the pin check live in one place rather than in two that can part. */
    if (iotdata_node_settings_scalar_index(argv[1]) == 0) {
        if (argc < 3) {
            _iotdata_node_settings_show_field(emit, argv[1], (unsigned)iotdata_node_settings_station(s), (unsigned)_iotdata_node_settings_default.station, "", iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION));
            return;
        }
        /* the console is refused too, not only the radio: the argument was somebody's decision about
           this box, and "unless you are sitting at it" is a weaker claim than the one they made */
        if (iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION)) {
            emit("station: PINNED on the command line -- restart without that argument to change it\n");
            return;
        }
        const int ki = iotdata_node_settings_key_index("node-station");
        if (ki < 0 || !iotdata_node_settings_key_write(s, ki, argv[2])) {
            /* A station is checked against the protocol's own rule, not just the field's width: 0 is
               not a station and the broadcast id would make this node answer every broadcast. */
            emit("station: '%s' is not an assignable station (1..%u)\n", argv[2], (unsigned)IOTDATA_STATION_ASSIGNABLE_MAX);
            return;
        }
        wrote = true;
    } else if (_iotdata_node_settings_same(argv[1], "report", false)) {
        if (argc < 3) {
            for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT; t++)
                if (iotdata_node_tlv_is_reportable(t))
                    _iotdata_node_settings_show_report(emit, s, t);
            return;
        }
        const int subject = iotdata_node_tlv_from_name(argv[2]);
        if (subject < 0) {
            emit("report: '%s' is not a reportable type\n", argv[2]);
            return;
        }
        if (argc < 4) {
            _iotdata_node_settings_show_report(emit, s, (uint8_t)subject);
            return;
        }
        if (iotdata_node_settings_report_is_pinned((uint8_t)subject)) {
            emit("report %s: PINNED on the command line -- restart without that argument to change it\n", argv[2]);
            return;
        }

        /* THE FIELD FORM, recognised by its shape and not by a flag: exactly three words after the
           subject, the first a bare trigger name and the second a field name. `on-period:360m` is
           not a bare trigger name -- it carries a colon -- so a list can never be read as this. */
        const int field = (argc == 6) ? _iotdata_node_settings_field(argv[4]) : -1;
        const uint8_t trigger = (argc == 6) ? iotdata_node_trigger_from_str(argv[3]) : (uint8_t)IOTDATA_NODE_TRIGGER_NONE;
        if (field >= 0 && trigger != IOTDATA_NODE_TRIGGER_NONE) {
            iotdata_node_settings_rule_t rules[IOTDATA_NODE_SETTINGS_RULES_MAX];
            const uint8_t n = iotdata_node_settings_rule_count(s, (uint8_t)subject);
            int at = -1;
            for (uint8_t j = 0; j < n; j++) {
                const iotdata_node_settings_rule_t *const have = iotdata_node_settings_rule_at(s, (uint8_t)subject, j);
                if (!have)
                    break;
                rules[j] = *have;
                if (have->trigger == trigger)
                    at = (int)j;
            }
            if (at < 0) {
                emit("report %s: there is no %s rule to edit -- assign a list to make one\n", argv[2], iotdata_node_trigger_str(trigger));
                return;
            }
            uint32_t v = 0;
            if (!_iotdata_node_settings_a2u(argv[5], &v) || v > 0xFFFFu) {
                emit("report %s %s %s: '%s' is not a number\n", argv[2], argv[3], argv[4], argv[5]);
                return;
            }
            if (field == _IOTDATA_NODE_SETTINGS_FIELD_PERIOD)
                rules[at].period_m = (uint16_t)v;
            else if (field == _IOTDATA_NODE_SETTINGS_FIELD_SCOPE)
                rules[at].scope = (uint16_t)v;
            else
                rules[at].specific = (uint16_t)v;
            if (!iotdata_node_settings_rules_set(s, (uint8_t)subject, rules, n)) {
                emit("report %s %s %s: %s was refused\n", argv[2], argv[3], argv[4], argv[5]);
                return;
            }
            wrote = true;
        } else {
            /* THE LIST FORM, through the key bridge, so the console, the config file and the command
               line cannot disagree about what a list means or what it refuses. */
            char value[IOTDATA_NODE_SETTINGS_RULES_STR_MAX], key[IOTDATA_NODE_SETTINGS_KEY_MAX] = { '\0' };
            size_t kn = 0;
            const char *const sname = iotdata_node_tlv_name((uint8_t)subject);
            if (!_iotdata_node_settings_join(value, sizeof(value), argc, argv, 3) || !_iotdata_node_settings_cat(key, sizeof(key), &kn, IOTDATA_NODE_SETTINGS_KEY_PREFIX) || !_iotdata_node_settings_cat(key, sizeof(key), &kn, "report-") ||
                !_iotdata_node_settings_cat(key, sizeof(key), &kn, sname)) {
                emit("report %s: that is too long to be a schedule\n", argv[2]);
                return;
            }
            const int ki = iotdata_node_settings_key_index(key);
            if (ki < 0 || !iotdata_node_settings_key_write(s, ki, value)) {
                emit("report %s: '%s' was refused\n", argv[2], value);
                emit("  a rule is <trigger>[:<n>m][/<scope>[/<specific>]], several are comma-separated, and `never` is a value\n");
                emit("  triggers: at-startup, on-period, on-change, on-event%s\n", (subject == IOTDATA_NODE_TLV_RECEIVE) ? "; RECEIVE's scope is its window in seconds and may not be 0" : "");
                return;
            }
            wrote = true;
        }
    } else {
        emit("sett: '%s'? try `sett` for what there is\n", argv[1]);
        return;
    }

    if (wrote) {
        /* Persisted NOW rather than on the tick, for the reason a settings write over the air is:
           a station id that is only in RAM is one a power cut takes back. */
        const bool ok = persists && iotdata_node_settings_commit(s, _iotdata_node_settings_console_state);
        /* the answer is what is now true, and ONLY about what was asked: re-entering with the same
           subject and no value is the read that pairs with the write just made */
        char *nargv[3] = { argv[0], argv[1], (argc > 2) ? argv[2] : NULL };
        iotdata_node_settings_console(emit, now_ms, _iotdata_node_settings_same(argv[1], "report", false) ? 3 : 2, nargv);
        if (!ok)
            emit("  (not persisted: this node has nowhere to write it)\n");
    }
}

/*
 * The settings as command-line options, for a --help -- the twin of iotdata_node_config_help().
 *
 * A host that reads "node-" lines out of its configuration file accepts them as arguments too, and
 * an argument is the ONLY way to pin one. A feature nobody can find is not a feature, so the list
 * that already knows every key generates this rather than a hand-kept paragraph going stale.
 */
static inline void iotdata_node_settings_help(const iotdata_node_console_emit_fn emit, const iotdata_node_settings_t *const s) {
    assert(emit);
    char key[IOTDATA_NODE_SETTINGS_KEY_MAX], val[32];
    emit("\n  the protocol's own settings -- stating one here PINS it for the run:\n");
    for (int k = 0; k < IOTDATA_NODE_SETTINGS_KEY_COUNT; k++)
        if (iotdata_node_settings_key_name(k, key, sizeof(key))) {
            char opt[IOTDATA_NODE_SETTINGS_KEY_MAX + 4] = { '-', '-' };
            size_t at = 2;
            for (const char *p = key; *p != '\0' && at + 1u < sizeof(opt); p++)
                opt[at++] = *p;
            opt[at] = '\0';
            if (s && iotdata_node_settings_key_read(s, k, val, sizeof(val)))
                emit("  %-34s default %s\n", opt, val);
            else
                emit("  %-34s\n", opt);
        }
}

/* Drop this into the application's iotdata_node_console_t array, beside IOTDATA_NODE_CONFIG_CONSOLE_COMMAND. */
#define IOTDATA_NODE_SETTINGS_CONSOLE_COMMAND { "sett", iotdata_node_settings_console, "show or set protocol settings: sett [station|report] ..." }

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONSOLE_H */

#endif /* IOTDATA_NODE_CONSOLE_SETTINGS_H */
