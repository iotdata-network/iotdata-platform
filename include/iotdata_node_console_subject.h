#ifndef IOTDATA_NODE_CONSOLE_SUBJECT_H
#define IOTDATA_NODE_CONSOLE_SUBJECT_H

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_console_subject.h -- ONE CONSOLE VERB PER NODE TLV, so every subject can be READ
// over the wire and not only over the air.
//
// WHY THIS EXISTS (Matt, 2026-12-03): *"we need to guarantee all commands, which we might not have
// yet ... we need to have commands matching all of the node tlvs."* Before this, a console offered
// `vers`, `stat`, `logl`, `boot`, `help` from the platform and `conf` / `sett` from their own
// modules -- six of the ten subjects had no console verb at all, so the only way to read a node's
// VARIANT, RECEIVE, CONTROL, DIAGNOSTICS, CONTENT or REQUEST was to ask it over the radio. On a
// duty-cycled sensor that is the worst available path: it needs a held frame, an open window, and a
// retry the down table will refuse for a day (see doc/node.md finding 19). A wired read needs none
// of those things.
//
// ONE HANDLER, NOT SIX RENDERERS, and that is the whole reason this file is short. Two generic
// mechanisms already existed and only needed joining up:
//   iotdata_node_build(n, type, ...)        builds ANY reportable subject -- the same builder the
//                                           air uses, so this cannot drift from what a request gets
//   iotdata_node_tlv_key_name(type, key)    names ANY subject's keys, from the keydef tables
// So the verb names the subject, the builder fills a buffer, and the walker prints named pairs. A
// subject added to the protocol gets a console verb by adding one row below, and nothing else.
//
// IT READS WHAT THE AIR WOULD SEND, WHICH IS THE POINT. This is not a second view of the node's
// state assembled by hand -- it is the actual report, built by the actual builder, rendered. A
// hand-written console view that disagreed with the wire would be worse than no view, because it
// would be believed. The cost is that a value prints as the bytes the protocol carries, with the
// key's own name beside it, rather than in whatever units a bespoke renderer might have chosen.
//
// NO SELECTION ARGUMENT, DELIBERATELY, and for the reason iotdata_node_console_report.h already
// gives: each subject's selection has its own grammar ([key...] for VERSION, [scope][key...] for
// STATUS, [scope][id:u16]* for CONFIG), that grammar exists once in the ARG_* kinds in
// iotdata_node_control.h, and writing a second parser here is exactly how two vocabularies come to
// disagree. So a verb shows the whole subject. Narrowing stays an air question until the ARG_*
// parser is reachable from a console.
//
// AND THESE ARE READ-ONLY. `sett` and `conf` keep their own richer handlers, because they WRITE and
// a write needs its own grammar and its own refusals. This file never writes anything.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

/* HOW A NODE SUPPLIES THE BUILDER. A function pointer rather than an iotdata_node_t, because the
   relay and the gateway are LAYERS with their own node_state_t and never call
   iotdata_node_attach() -- so a signature naming iotdata_node_t would have fitted the template's
   sensors and nothing else. Same shape, and same reason, as the emit seam in console_report.h. */
typedef int (*iotdata_node_subject_console_build_fn)(uint8_t subject, uint8_t *buf, size_t size);

static iotdata_node_subject_console_build_fn _iotdata_node_subject_console_build = NULL;

static inline void iotdata_node_subject_console_attach(const iotdata_node_subject_console_build_fn build) {
    _iotdata_node_subject_console_build = build;
}

/* THE CONSOLE'S FOUR-LETTER VOCABULARY, WRITTEN DOWN ONCE.
 *
 * These are the same words the control tool and the test harness already send over the air, which
 * is not a coincidence to be preserved by memory: one word per subject across every door is what
 * stops `vari` at a console and `variant` on the wire becoming two different questions. The
 * four-letter form is the air's, so this table is the console agreeing with it rather than
 * inventing a parallel set.
 *
 * `report` IS NOT HERE, and that distinction cost a conversation worth recording (2026-12-03):
 * `report <subject>` is a STIMULUS -- it builds a report and hands it to the transport, which is
 * what makes `node stat`'s counters readable against a known number of attempts. `requ` below is a
 * SUBJECT, whose report happens to be the inventory of what this node may be asked. Renaming one to
 * the other would have given `requ` the opposite meaning at the console from the one it has on the
 * air, where `requ X` answers ABOUT X and never WITH X. */
static const struct {
    const char *verb;
    uint8_t subject;
} iotdata_node_subject_console_verbs[] = {
    { "recv", IOTDATA_NODE_TLV_RECEIVE },
    { "vari", IOTDATA_NODE_TLV_VARIANT },
    { "ctrl", IOTDATA_NODE_TLV_CONTROL },
    { "diag", IOTDATA_NODE_TLV_DIAGNOSTICS },
    { "cont", IOTDATA_NODE_TLV_CONTENT },
    { "requ", IOTDATA_NODE_TLV_REQUEST },
};

static inline int _iotdata_node_subject_console_of(const char *const verb) {
    if (verb)
        for (size_t i = 0; i < sizeof iotdata_node_subject_console_verbs / sizeof iotdata_node_subject_console_verbs[0]; i++)
            if (!strcmp(verb, iotdata_node_subject_console_verbs[i].verb))
                return (int)iotdata_node_subject_console_verbs[i].subject;
    return -1;
}

// ------------------------------------------------------------------------------------------------------------------------

/* HOW BIG A LOCAL READ MAY BE. Not the packet budget: this never goes near a radio, so the only
   bound is the console's own line budget and the stack it sits on. 256 is the protocol's maximum
   packet, so a full report always fits and a PARTIAL-paging subject shows its first chunk. */
#ifndef IOTDATA_NODE_CONSOLE_SUBJECT_BYTES
#define IOTDATA_NODE_CONSOLE_SUBJECT_BYTES 256
#endif

/* ONE RENDERED LINE. A 256-byte value is 512 hex digits, which no console line budget wants and no
   reader does either -- so a long value is TRUNCATED by snprintf rather than wrapped, and the
   report's own byte count is printed above it so a truncated line cannot be mistaken for the whole
   value. */
#ifndef IOTDATA_NODE_CONSOLE_SUBJECT_LINE
#define IOTDATA_NODE_CONSOLE_SUBJECT_LINE 200
#endif

/* THE VALUE, PRINTED AS WHAT IT IS -- AND IN ONE emit() CALL, WHICH IS NOT A STYLE CHOICE.
 *
 * The console's emit prepends a `C (<ms>) ` tag to EVERY call, which is what makes its output
 * scriptable (see the C-tagged output convention in iotdata_command.h). So a loop that emitted one
 * byte at a time produced one tag per byte: the first run of this file rendered a 140-byte VARIANT
 * report as `C (851) 00C (851) 08C (851) 00...` for a hundred lines of screen. Measured on hardware,
 * not reasoned about. **One line, one emit.**
 *
 * A key's WIDTH is in the keydef tables and its SIGN is not -- the trap recorded in doc/node.md as
 * the day's fifth defect, where an i8 rendered as 215 for -41. So this does not guess: 1/2/4-byte
 * values print unsigned and, where the high bit is set, with their signed reading beside them. A
 * renderer that picked one would be wrong for half the keys. */
static inline void _iotdata_node_subject_console_value(const iotdata_node_console_emit_fn emit, const char *const name, const uint8_t key, const uint8_t *const val, const uint8_t vlen) {
    char line[IOTDATA_NODE_CONSOLE_SUBJECT_LINE];
    size_t n = 0;

/* APPEND, BOUNDED, TRACKING THE LENGTH. snprintf_inline() in device/d_format.h returns a `char *`
   for chaining, not a length, so it cannot drive a cursor -- the first draft of this file added a
   POINTER to a size_t and the compiler was right to be the one that found it. */
#define _SUBJECT_CAT(...)                                                 \
    do {                                                                  \
        const int r_ = snprintf(line + n, sizeof(line) - n, __VA_ARGS__); \
        if (r_ > 0)                                                       \
            n += (size_t)r_;                                              \
        if (n >= sizeof(line))                                            \
            n = sizeof(line) - 1u;                                        \
    } while (0)

    /* A KEY THIS BUILD CANNOT NAME IS SAID OUT LOUD rather than printed blank: the keydef table is
       the contract, and a nameless key means the builder and the table disagree -- the shape of the
       bug that published `content_persistent` as a number for want of a decoder. */
    if (name)
        _SUBJECT_CAT("  %-22s ", name);
    else
        _SUBJECT_CAT("  %-16s [0x%02X] ", "(unnamed)", key);

    if (vlen == 0)
        _SUBJECT_CAT("(present)");
    else if (vlen <= 4u) {
        uint32_t u = 0;
        for (uint8_t i = 0; i < vlen; i++)
            u = (uint32_t)((u << 8) | val[i]);
        if ((val[0] & 0x80u) != 0u) {
            const int32_t s = (vlen == 1) ? (int32_t)(int8_t)u : (vlen == 2) ? (int32_t)(int16_t)u : (int32_t)u;
            _SUBJECT_CAT("%u (signed %d)", (unsigned)u, (int)s);
        } else
            _SUBJECT_CAT("%u", (unsigned)u);
    } else {
        /* A STRING IS THE COMMON LONG VALUE on this protocol (VERSION's fields, VARIANT's labels),
           so it is worth printing as one when every byte is printable -- and worth NOT guessing
           otherwise. VARIANT's `labels` is a NUL-SEPARATED LIST, so NUL counts as printable here
           and renders as `|`: without that the one value a reader most wants falls back to hex. */
        bool printable = true;
        for (uint8_t i = 0; i < vlen && printable; i++)
            printable = (val[i] == 0x00u) || (val[i] >= 0x20u && val[i] < 0x7Fu);
        if (printable) {
            _SUBJECT_CAT("\"");
            for (uint8_t i = 0; i < vlen; i++)
                _SUBJECT_CAT("%c", (val[i] == 0x00u) ? '|' : (char)val[i]);
            _SUBJECT_CAT("\"");
        } else
            for (uint8_t i = 0; i < vlen; i++)
                _SUBJECT_CAT("%02X", val[i]);
    }
#undef _SUBJECT_CAT
    emit("%s\n", line);
}

__attribute__((unused)) static void iotdata_node_subject_console(const iotdata_node_console_emit_fn emit, __attribute__((unused)) const uint32_t now_ms, const int argc, char **const argv) {
    assert(emit);
    const int subject = _iotdata_node_subject_console_of((argc > 0 && argv[0]) ? argv[0] : NULL);
    /* UNREACHABLE BY CONSTRUCTION -- the verb got here because it is in the table that registered
       it -- and said anyway, because "unreachable" is a claim about code that was true when it was
       written. A row added to the table above with no matching command macro would land here. */
    if (subject < 0) {
        emit("%s: not a subject verb\n", (argc > 0 && argv[0]) ? argv[0] : "?");
        return;
    }
    const char *const nm = iotdata_node_subject_name((uint8_t)subject);
    if (!_iotdata_node_subject_console_build) {
        emit("%s: no builder attached on this node, so %s cannot be read here\n", argv[0], nm ? nm : "?");
        return;
    }

    uint8_t buf[IOTDATA_NODE_CONSOLE_SUBJECT_BYTES];
    const int len = _iotdata_node_subject_console_build((uint8_t)subject, buf, sizeof(buf));
    /* THREE OUTCOMES, AND THEY ARE NOT ONE. A refusal (negative) means this node does not offer the
       subject at all -- a gateway has no VARIANT to report, which is an answer. An EMPTY report
       (zero) means it offers the subject and has nothing to say in it, which is a different answer
       and the one that would read as a fault if the two were collapsed: see the VARIANT work, where
       an empty suite is the loud answer and a plausible nine is the quiet wrong one. */
    if (len < 0) {
        emit("%s: this node does not report %s\n", argv[0], nm ? nm : "?");
        return;
    }
    emit("%s: %s report, %d byte(s)%s\n", argv[0], nm ? nm : "?", len, (len == 0) ? " -- EMPTY, which is an answer and not a gap" : "");

    size_t cursor = 0;
    uint8_t key = 0, vlen = 0;
    const uint8_t *val = NULL;
    unsigned pairs = 0;
    while (iotdata_kvr_next(buf, (size_t)len, &cursor, &key, &val, &vlen)) {
        _iotdata_node_subject_console_value(emit, iotdata_node_tlv_key_name((uint8_t)subject, key), key, val, vlen);
        pairs++;
    }
    if (len > 0 && pairs == 0)
        emit("  (no key/value pairs decoded -- the report is not in kv form, or it is malformed)\n");
}

// ------------------------------------------------------------------------------------------------------------------------

/* REGISTERED THE WAY `conf` AND `sett` ARE: one row per verb in the app's console table, and one
   attach call. A node that wants none of them carries none of this. */
#define IOTDATA_NODE_RECEIVE_CONSOLE_COMMAND     { "recv", iotdata_node_subject_console, "show the RECEIVE report: when this node can be reached" }
#define IOTDATA_NODE_VARIANT_CONSOLE_COMMAND     { "vari", iotdata_node_subject_console, "show the VARIANT report: which telemetry it originates" }
#define IOTDATA_NODE_CONTROL_CONSOLE_COMMAND     { "ctrl", iotdata_node_subject_console, "show the CONTROL report: what this node may be TOLD" }
#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_COMMAND { "diag", iotdata_node_subject_console, "show the DIAGNOSTICS report: the recorder's own state" }
#define IOTDATA_NODE_CONTENT_CONSOLE_COMMAND     { "cont", iotdata_node_subject_console, "show the CONTENT report: what it holds and offers" }
#define IOTDATA_NODE_REQUEST_CONSOLE_COMMAND     { "requ", iotdata_node_subject_console, "show the REQUEST report: what this node may be ASKED" }

/* ALL SIX AT ONCE, which is what a node that simply wants the full vocabulary writes. Comma-
   terminated so it drops into a table beside the app's own rows. */
#define IOTDATA_NODE_SUBJECT_CONSOLE_COMMANDS \
    IOTDATA_NODE_RECEIVE_CONSOLE_COMMAND,     \
    IOTDATA_NODE_VARIANT_CONSOLE_COMMAND,     \
    IOTDATA_NODE_CONTROL_CONSOLE_COMMAND,     \
    IOTDATA_NODE_DIAGNOSTICS_CONSOLE_COMMAND, \
    IOTDATA_NODE_CONTENT_CONSOLE_COMMAND,     \
    IOTDATA_NODE_REQUEST_CONSOLE_COMMAND

// ------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONSOLE_SUBJECT_H */
