#ifndef IOTDATA_NODE_DIAGNOSTICS_NODE_H
#define IOTDATA_NODE_DIAGNOSTICS_NODE_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_diagnostics_node.h - what the NODE PLATFORM itself did. Four records:
//
//     ND    a SUBJECT's own lifecycle: version startup, version requested, version reported,
//           version transmitted -- and the same four for every other subject
//     NDC   the CONSOLE: a verb arrived, and what came of it
//     NDS   SETTINGS: a value loaded, applied, committed, pinned or refused
//     NDT   one fact as key=value, for what a fixed field cannot hold -- the version string at
//           startup, a settings value that is text. The escape hatch, exactly as PWD is for
//           power: a key that turns out permanent and load-bearing graduates to a field
//
// AN ADDITION beside iotdata_node_diagnostics.h, in the model that file describes. This one is
// different from power and frame in one way that matters: its records are written from INSIDE the
// node platform, not by an application, so it carries the seam that lets a node header record
// something without depending on the recorder.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SEAM, AND WHY IT IS A MACRO
//
// A node header includes nothing (the app's include order is the dependency graph) and must not
// depend on the recorder: iotdata_node_runtime.h is included by every unit suite, three apps and
// two role layers, and the recorder is a singleton with a pool, a blackbox and an RTC_NOINIT
// array behind it. Pulling that into every TU that wants to encode a VERSION report is backwards,
// and it is also the platform seam rule (iotdata-platform-seam): a node header returns facts and
// takes callbacks; it does not reach upward.
//
// So each instrumented header declares the no-op itself:
//
//     #ifndef IOTDATA_NODE_DIAG
//     #define IOTDATA_NODE_DIAG(...) ((void)0)
//     #define _IOTDATA_NODE_DIAG_DEFAULTED 1
//     #endif
//
// and THIS file defines the real one. Three consequences, all of them wanted:
//   - a build with no recorder compiles the calls to nothing -- no pointer, no branch, no cost
//   - every existing suite keeps compiling with no edit at all
//   - `grep IOTDATA_NODE_DIAG` is the list of instrumentation points
//
// THE ORDER IS LOAD-BEARING, SO IT IS A BUILD ERROR AND NOT A SURPRISE. Include this AFTER the
// core and BEFORE the node headers. Get it the other way round and every instrumented header has
// already compiled its own no-op -- the build would succeed and the node would record nothing,
// which is the silent-in-the-safe-direction failure that findings 11, 21, 22, 30 and 31 all are.
// The sentinel below turns it into a diagnostic at the point of the mistake.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef _IOTDATA_NODE_DIAG_DEFAULTED
#error \
    "iotdata_node_diagnostics_node.h is included AFTER a node header that it instruments, so that header has already compiled its no-op fallback and would record nothing. Include it before iotdata_node_runtime.h / _settings.h / _console.h / _schedule.h."
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHERE A SUBJECT GOT TO, and the order is the path a subject takes through the node. A reader
   that sees REQUEST with no BUILD after it is looking at the gap between the two, which is the
   shape of findings 1 and 15 -- a node that accepted a question and answered nothing. */
typedef enum {
    IOTDATA_NODE_BB_ND_STARTUP = 0, /* the node came up and this subject has something to say  */
    IOTDATA_NODE_BB_ND_REQUEST,     /* somebody ASKED for it, over the air or at the console    */
    IOTDATA_NODE_BB_ND_REPORT,      /* a schedule rule fired for it: nobody asked               */
    IOTDATA_NODE_BB_ND_BUILD,       /* a report was encoded: `len` is how many bytes            */
    IOTDATA_NODE_BB_ND_TRANSMIT,    /* and went out                                            */
    IOTDATA_NODE_BB_ND_PROCESS,     /* an inbound write or command FOR this subject was applied */
    IOTDATA_NODE_BB_ND_REFUSED,     /* and this one is not: `result` says why                   */
} iotdata_node_bb_nd_event_t;

/* WHAT CAME OF IT. Deliberately small and deliberately not an errno: the question a log answers is
   "did this work, and if not whose decision was it". */
typedef enum {
    IOTDATA_NODE_BB_ND_OK = 0,
    IOTDATA_NODE_BB_ND_PARTIAL, /* it did not fit one frame: see PARTIAL                       */
    /* NOTHING IN IT, and that is an ANSWER rather than a failure: an empty report (a sensor asked
       for mesh status), or a write every field of which the node already had. This value began
       life in the EVENT enum above, where two call sites then passed it as a RESULT -- caught by
       -Wenum-conversion the first time the two enums met in one build, which is the whole argument
       for a typedef'd enum per axis instead of a pile of uint8_t codes. */
    IOTDATA_NODE_BB_ND_EMPTY,
    IOTDATA_NODE_BB_ND_UNRECEIVABLE, /* the subject is not receivable here                     */
    IOTDATA_NODE_BB_ND_UNKNOWN,      /* the subject, key or scope was not one of ours               */
    IOTDATA_NODE_BB_ND_INVALID,      /* it was ours and it was malformed                            */
    IOTDATA_NODE_BB_ND_PINNED,       /* refused on purpose: an argv pin, a frozen report rule        */
    IOTDATA_NODE_BB_ND_NOSPACE,      /* the buffer, the table or the store was full                  */
    IOTDATA_NODE_BB_ND_NOTREADY,     /* asked before whatever answers it was attached               */
} iotdata_node_bb_nd_result_t;

/* THE CONSOLE's own verdicts, which are not the node's: a console verb is text, and the ways text
   goes wrong are its own. */
typedef enum {
    IOTDATA_NODE_BB_NDC_RAN = 0, /* a verb was recognised and ran                               */
    IOTDATA_NODE_BB_NDC_UNKNOWN, /* no such verb                                                 */
    IOTDATA_NODE_BB_NDC_USAGE,   /* the verb, the wrong arguments                                */
    IOTDATA_NODE_BB_NDC_REFUSED, /* understood, and declined                                     */
} iotdata_node_bb_ndc_result_t;

/* AND SETTINGS'. A settings write has more ways of being correct-but-ineffective than anything
   else in the node -- it can be refused, pinned, identical, or applied and never committed -- and
   every one of those looks the same from outside. That is finding 30's whole shape. */
typedef enum {
    IOTDATA_NODE_BB_NDS_LOAD = 0, /* restored from the state block                              */
    IOTDATA_NODE_BB_NDS_DEFAULT,  /* nothing to restore: the build's own values                 */
    IOTDATA_NODE_BB_NDS_APPLY,    /* a write arrived and CHANGED something                      */
    IOTDATA_NODE_BB_NDS_SAME,     /* a write arrived and changed nothing -- not a failure       */
    IOTDATA_NODE_BB_NDS_COMMIT,   /* written through to the store                               */
    IOTDATA_NODE_BB_NDS_PIN,      /* pinned, so later writes will be refused                    */
    IOTDATA_NODE_BB_NDS_REFUSED,  /* refused: `result` says whether it was pinned or invalid     */
} iotdata_node_bb_nds_event_t;

#define IOTDATA_NODE_BB_ND_NO_STATION 0xFFFFu /* nobody asked: this node's own doing */

// @blackbox tag=ND
typedef struct {
    uint8_t subject;  /* IOTDATA_NODE_TLV_*                                                    */
    uint8_t event;    /* iotdata_node_bb_nd_event_t                                            */
    uint8_t result;   /* iotdata_node_bb_nd_result_t                                           */
    uint8_t trigger;  /* IOTDATA_NODE_TRIGGER_* for a REPORT: WHY it fired. 0 = not applicable */
    uint16_t station; /* who asked, or IOTDATA_NODE_BB_ND_NO_STATION. HEX in the record: I.13  */
    uint16_t len;     /* bytes built or sent, 0 where the event has no size                     */
} iotdata_node_bb_node_t;

// @blackbox tag=NDC
typedef struct {
    char verb[16];   /* as typed, truncated: the vocabulary's words are short                  */
    uint8_t argc;    /* how many words followed it                                             */
    uint8_t result;  /* iotdata_node_bb_ndc_result_t                                           */
    uint8_t subject; /* the TLV it resolved to, or 0 for a verb that is not a subject's door    */
} iotdata_node_bb_node_console_t;

// @blackbox tag=NDS
typedef struct {
    uint8_t event;   /* iotdata_node_bb_nds_event_t                                            */
    uint8_t result;  /* iotdata_node_bb_nd_result_t                                            */
    int16_t key;     /* the settings key index, or -1 for the block as a whole                 */
    uint8_t subject; /* for a report rule: whose. 0 for a scalar                                */
    uint32_t value;  /* the new value, where one number says it                                 */
} iotdata_node_bb_node_settings_t;

// @blackbox tag=NDT
typedef struct {
    uint8_t subject;
    char key[16];
    char value[64]; /* last in the line, so it may contain commas */
} iotdata_node_bb_node_text_t;

extern const blackbox_struct_config_t iotdata_node_blackbox_config_node;
extern const blackbox_struct_config_t iotdata_node_blackbox_config_node_console;
extern const blackbox_struct_config_t iotdata_node_blackbox_config_node_settings;
extern const blackbox_struct_config_t iotdata_node_blackbox_config_node_text;

/* Against any handle. */
static inline int iotdata_node_blackbox_node(blackbox_handle_t *h, const uint8_t subject, const iotdata_node_bb_nd_event_t event, const uint16_t station, const uint16_t len, const iotdata_node_bb_nd_result_t result, const uint8_t trigger) {
    return blackbox_insert(h, &iotdata_node_blackbox_config_node, &(const iotdata_node_bb_node_t){ .subject = subject, .event = (uint8_t)event, .result = (uint8_t)result, .trigger = trigger, .station = station, .len = len });
}

static inline int iotdata_node_blackbox_node_console(blackbox_handle_t *h, const char *const verb, const uint8_t argc, const uint8_t subject, const iotdata_node_bb_ndc_result_t result) {
    iotdata_node_bb_node_console_t r = { .verb = { 0 }, .argc = argc, .result = (uint8_t)result, .subject = subject };
    (void)snprintf(r.verb, sizeof(r.verb), "%s", verb ? verb : "");
    return blackbox_insert(h, &iotdata_node_blackbox_config_node_console, &r);
}

static inline int iotdata_node_blackbox_node_settings(blackbox_handle_t *h, const iotdata_node_bb_nds_event_t event, const int16_t key, const uint8_t subject, const uint32_t value, const iotdata_node_bb_nd_result_t result) {
    return blackbox_insert(h, &iotdata_node_blackbox_config_node_settings, &(const iotdata_node_bb_node_settings_t){ .event = (uint8_t)event, .result = (uint8_t)result, .key = key, .subject = subject, .value = value });
}

static inline int iotdata_node_blackbox_node_text(blackbox_handle_t *h, const uint8_t subject, const char *const key, const char *const value) {
    iotdata_node_bb_node_text_t r = { .subject = subject, .key = { 0 }, .value = { 0 } };
    (void)snprintf(r.key, sizeof(r.key), "%s", key ? key : "");
    (void)snprintf(r.value, sizeof(r.value), "%s", value ? value : "");
    return blackbox_insert(h, &iotdata_node_blackbox_config_node_text, &r);
}

#if IOTDATA_NODE_DIAGNOSTICS

static inline void iotdata_node_diagnostics_node(const uint8_t subject, const iotdata_node_bb_nd_event_t event, const uint16_t station, const uint16_t len, const iotdata_node_bb_nd_result_t result, const uint8_t trigger) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_node(&_iotdata_node_diagnostics_handle, subject, event, station, len, result, trigger);
}
static inline void iotdata_node_diagnostics_node_console_event(const char *const verb, const uint8_t argc, const uint8_t subject, const iotdata_node_bb_ndc_result_t result) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_node_console(&_iotdata_node_diagnostics_handle, verb, argc, subject, result);
}
static inline void iotdata_node_diagnostics_node_settings(const iotdata_node_bb_nds_event_t event, const int16_t key, const uint8_t subject, const uint32_t value, const iotdata_node_bb_nd_result_t result) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_node_settings(&_iotdata_node_diagnostics_handle, event, key, subject, value, result);
}
static inline void iotdata_node_diagnostics_node_text(const uint8_t subject, const char *const key, const char *const value) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_node_text(&_iotdata_node_diagnostics_handle, subject, key, value);
}

#else /* !IOTDATA_NODE_DIAGNOSTICS -- compiled out, and every call site still type-checks */

static inline void iotdata_node_diagnostics_node(__attribute__((unused)) const uint8_t subject, __attribute__((unused)) const iotdata_node_bb_nd_event_t event, __attribute__((unused)) const uint16_t station,
                                                 __attribute__((unused)) const uint16_t len, __attribute__((unused)) const iotdata_node_bb_nd_result_t result, __attribute__((unused)) const uint8_t trigger) {
}
static inline void iotdata_node_diagnostics_node_console_event(__attribute__((unused)) const char *const verb, __attribute__((unused)) const uint8_t argc, __attribute__((unused)) const uint8_t subject,
                                                               __attribute__((unused)) const iotdata_node_bb_ndc_result_t result) {
}
static inline void iotdata_node_diagnostics_node_settings(__attribute__((unused)) const iotdata_node_bb_nds_event_t event, __attribute__((unused)) const int16_t key, __attribute__((unused)) const uint8_t subject,
                                                          __attribute__((unused)) const uint32_t value, __attribute__((unused)) const iotdata_node_bb_nd_result_t result) {
}
static inline void iotdata_node_diagnostics_node_text(__attribute__((unused)) const uint8_t subject, __attribute__((unused)) const char *const key, __attribute__((unused)) const char *const value) {
}

#endif /* IOTDATA_NODE_DIAGNOSTICS */

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SEAM ITSELF -- defined here, no-opped by each instrumented header when this file is absent
// -----------------------------------------------------------------------------------------------------------------------------------------

/* NAMED IOTDATA_NODE_TRACE_* UNTIL 2026-12-03, and renamed on sight: `trace` and `rule` were two
   words this tree did not otherwise use, and a reader meeting either had to learn a vocabulary to
   find out it meant diagnostics and the scheduler.

   THE ADJACENCY THAT USED TO BE HERE IS GONE (I.16, 2026-12-08). The library's wire family that
   shared this prefix -- IOTDATA_NODE_DIAG_BLACKBOX, "what DIAGNOSTICS DATA holds" -- is now
   IOTDATA_NODE_DIAGNOSTICS_TYPE_*, named after the key it rides with. So `IOTDATA_NODE_DIAG_*` is
   exactly these five macros and nothing else: ours, function-like, and a sweep over the prefix
   returns one family. The five names below are now safe to extend, and a second wire value no
   longer lands in the middle of them. */
#define IOTDATA_NODE_DIAG(subject, event, station, len, result)        iotdata_node_diagnostics_node((uint8_t)(subject), (event), (uint16_t)(station), (uint16_t)(len), (result), 0u)
/* THE SCHEDULER'S OWN, because WHY a report fired is the question a cadence log exists to answer,
   and `trigger` is the only field that says it: at-startup, on-period, on-change, on-event. */
#define IOTDATA_NODE_DIAG_SCHEDULE(subject, trigger, len, result)      iotdata_node_diagnostics_node((uint8_t)(subject), IOTDATA_NODE_BB_ND_REPORT, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)(len), (result), (uint8_t)(trigger))
#define IOTDATA_NODE_DIAG_CONSOLE(verb, argc, subject, result)         iotdata_node_diagnostics_node_console_event((verb), (uint8_t)(argc), (uint8_t)(subject), (result))
#define IOTDATA_NODE_DIAG_SETTINGS(event, key, subject, value, result) iotdata_node_diagnostics_node_settings((event), (int16_t)(key), (uint8_t)(subject), (uint32_t)(value), (result))
#define IOTDATA_NODE_DIAG_TEXT(subject, key, value)                    iotdata_node_diagnostics_node_text((uint8_t)(subject), (key), (value))

// -----------------------------------------------------------------------------------------------------------------------------------------
// IMPLEMENTATION
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_BLACKBOX_IMPLEMENTATION

static int iotdata_node_bb__enc_node(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_node_t *r = (const iotdata_node_bb_node_t *)data;
    char st[8], tg[6];
    _IOTDATA_NODE_BB_STATION(st, r->station, IOTDATA_NODE_BB_ND_NO_STATION); /* absent: nobody asked  */
    _IOTDATA_NODE_BB_NUM(tg, r->trigger, 0);                                 /* absent: no rule fired */
    return snprintf(out, n, "%u,%u,%u,%s,%u,%s", (unsigned)r->subject, (unsigned)r->event, (unsigned)r->result, st, (unsigned)r->len, tg);
}
static int iotdata_node_bb__dec_node(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_node_t *r = (iotdata_node_bb_node_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 1)))
        return -1; /* subject and event are the two that are never absent */
    r->subject = (uint8_t)iotdata_node_bb__field_num(in, 0, 0);
    r->event = (uint8_t)iotdata_node_bb__field_num(in, 1, IOTDATA_NODE_BB_ND_STARTUP);
    r->result = (uint8_t)iotdata_node_bb__field_num(in, 2, IOTDATA_NODE_BB_ND_OK);
    r->station = (uint16_t)iotdata_node_bb__field_station(in, 3, IOTDATA_NODE_BB_ND_NO_STATION);
    r->len = (uint16_t)iotdata_node_bb__field_num(in, 4, 0);
    r->trigger = (uint8_t)iotdata_node_bb__field_num(in, 5, 0);
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_node = { "ND", iotdata_node_bb__enc_node, iotdata_node_bb__dec_node, false /* ordinary node work */ };

static int iotdata_node_bb__enc_node_console(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_node_console_t *r = (const iotdata_node_bb_node_console_t *)data;
    return snprintf(out, n, "%u,%u,%u,%s", (unsigned)r->result, (unsigned)r->argc, (unsigned)r->subject, r->verb);
}
static int iotdata_node_bb__dec_node_console(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_node_console_t *r = (iotdata_node_bb_node_console_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 0)))
        return -1;
    r->result = (uint8_t)iotdata_node_bb__field_num(in, 0, IOTDATA_NODE_BB_NDC_RAN);
    r->argc = (uint8_t)iotdata_node_bb__field_num(in, 1, 0);
    r->subject = (uint8_t)iotdata_node_bb__field_num(in, 2, 0);
    iotdata_node_bb__field_str(in, 3, r->verb, sizeof(r->verb), true); /* LAST, so a verb is never cut at a comma it does not have */
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_node_console = { "NDC", iotdata_node_bb__enc_node_console, iotdata_node_bb__dec_node_console, false };

static int iotdata_node_bb__enc_node_settings(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_node_settings_t *r = (const iotdata_node_bb_node_settings_t *)data;
    char key[8];
    _IOTDATA_NODE_BB_NUM(key, r->key, -1); /* absent: about the block, not about one key */
    return snprintf(out, n, "%u,%u,%s,%u,%lu", (unsigned)r->event, (unsigned)r->result, key, (unsigned)r->subject, (unsigned long)r->value);
}
static int iotdata_node_bb__dec_node_settings(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_node_settings_t *r = (iotdata_node_bb_node_settings_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 1)))
        return -1;
    r->event = (uint8_t)iotdata_node_bb__field_num(in, 0, IOTDATA_NODE_BB_NDS_LOAD);
    r->result = (uint8_t)iotdata_node_bb__field_num(in, 1, IOTDATA_NODE_BB_ND_OK);
    r->key = (int16_t)iotdata_node_bb__field_num(in, 2, -1);
    r->subject = (uint8_t)iotdata_node_bb__field_num(in, 3, 0);
    r->value = (uint32_t)iotdata_node_bb__field_num(in, 4, 0);
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_node_settings = { "NDS", iotdata_node_bb__enc_node_settings, iotdata_node_bb__dec_node_settings, false };

static int iotdata_node_bb__enc_node_text(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_node_text_t *r = (const iotdata_node_bb_node_text_t *)data;
    return snprintf(out, n, "%u,%s,%s", (unsigned)r->subject, r->key, r->value);
}
static int iotdata_node_bb__dec_node_text(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_node_text_t *r = (iotdata_node_bb_node_text_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 1)))
        return -1;
    r->subject = (uint8_t)iotdata_node_bb__field_num(in, 0, 0);
    iotdata_node_bb__field_str(in, 1, r->key, sizeof(r->key), false);
    iotdata_node_bb__field_str(in, 2, r->value, sizeof(r->value), true);
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_node_text = { "NDT", iotdata_node_bb__enc_node_text, iotdata_node_bb__dec_node_text, false };

#endif /* IOTDATA_NODE_BLACKBOX_IMPLEMENTATION */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_DIAGNOSTICS_NODE_H */
