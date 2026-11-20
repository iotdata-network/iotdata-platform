
#ifndef IOTDATA_NODE_SETTINGS_H
#define IOTDATA_NODE_SETTINGS_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_settings.h - the PROTOCOL's own settings: station id, reporting schedule, receive
// schedule. Read and written as one TLV, persisted in the node state block.
//
// NOT CONFIG. Config is what the DEVICE is set to -- a sample interval, a threshold, a calibration
// coefficient -- and it is entirely the implementation's. This is what the PROTOCOL is set to, it
// is the same on every node, and the library owns it.
//
// NOT CONTROL EITHER. These used to be control actions, `set-station` and `set-trigger`, which is
// a write wearing a verb's clothes: an action has no defined answer, so a rejected or clamped value
// looked exactly like a successful one. As a mutable type the rule that already governs CONFIG
// applies -- a write assigns and then returns WHAT IS NOW TRUE -- and reading the whole schedule is
// one request rather than one round trip per subject.
//
// PERSISTENCE IS MANDATORY. A node whose station id cannot be changed and retained cannot be
// commissioned in the field. The store is the node state block, and a write FLUSHES immediately
// rather than deferring: iotdata_node_state_touch() is write-behind, and a promise is not a fact.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* How many subjects a node keeps a schedule for. The system types, plus room for a few of a
   vendor's own -- a dimensioning choice, not a protocol limit. */
#ifndef IOTDATA_NODE_SETTINGS_REPORT_MAX
#define IOTDATA_NODE_SETTINGS_REPORT_MAX (IOTDATA_NODE_TLV_SYSTEM_COUNT + 4)
#endif

#define IOTDATA_NODE_SETTINGS_STATE_TAG     0x53455431u /* "SET1" */
/* 3: the receive window became SECONDS. The layout did not move -- same offset, same width -- which
   is exactly why this had to be bumped: the loader matches on tag, version and size, so without it
   every node already in the field restores a millisecond count as a second count and comes back
   holding its receiver on for 5000 SECONDS. The cost is that the block defaults, and the station
   is the only thing in it that cannot be re-derived, so a commissioned node needs commissioning
   again. That is a visit; the alternative was a fleet with an 83-minute receive window. */
#define IOTDATA_NODE_SETTINGS_STATE_VERSION 3u

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

typedef struct {
    uint8_t subject;
    uint16_t flags;    /* IOTDATA_NODE_REPORT_* */
    uint16_t period_s; /* the ON_PERIOD cadence */
    uint16_t change_s; /* the MINIMUM interval between ON_CHANGE emissions */
    uint16_t events;   /* a bitmask the SUBJECT owns */
} iotdata_node_settings_report_t;

/* The persisted image. Kept plain and flat: iotdata_node_state_insert() takes a pointer to the live
   struct, so this IS what lands in the datastore, and a layout change must bump the version. */
typedef struct {
    uint16_t station;
    uint16_t window_s;   /* how long the receiver stays on  */
    uint16_t interval_m; /* how often it opens, in MINUTES  */
    uint16_t offset_m;   /* phase within the interval, MINUTES -- declared, not yet consumed */
    uint8_t report_count;
    iotdata_node_settings_report_t report[IOTDATA_NODE_SETTINGS_REPORT_MAX];
} iotdata_node_settings_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE DEFAULTS UNDER THE SETTINGS
//
// What a node comes up as before anything has been written to it -- the values iotdata_node_settings_defaults()
// SEEDS, not values a reader falls back to. Nothing reads them at run time: seeding copies them into
// the settings block once and from then on the block is the only answer to the question.
//
// They live here rather than in one node's own module because a default that each node picks
// separately is not a default, it is a coincidence. (They were local to the relay. The gateway,
// having no copy, came up with ZERO -- no startup burst, no periodic anything -- which nobody
// decided and nobody could see.)
//
// An application overrides any of them before including this header.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP
#define IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP ((1u << IOTDATA_NODE_TLV_VERSION) | (1u << IOTDATA_NODE_TLV_VARIANT))
#endif

/* Six hours. Slow on purpose: STATUS is a heartbeat, and on a shared 2.4kbps channel a fleet's
   heartbeats are the traffic nobody accounted for. */
#ifndef IOTDATA_NODE_SETTINGS_DEFAULT_PERIOD_STATUS_S
#define IOTDATA_NODE_SETTINGS_DEFAULT_PERIOD_STATUS_S 21600u
#endif

/* How long the receiver stays on, and how often it opens. An application that listens on some
   other cadence overrides these before including; what matters is that the node HAS an answer.
 *
 * THE SAME NUMBER THE PROTOCOL ASSUMES, by derivation rather than by coincidence. A holder that
   hears no duration assumes IOTDATA_NODE_RECEIVE_WINDOW_S_DEFAULT (iotdata_node.h), so a node
   whose own window disagreed with it would be the odd case rather than the normal one -- and two
   copies of the number is how they come to disagree. */
#ifndef IOTDATA_NODE_SETTINGS_DEFAULT_WINDOW_S
#define IOTDATA_NODE_SETTINGS_DEFAULT_WINDOW_S IOTDATA_NODE_RECEIVE_WINDOW_S_DEFAULT
#endif

/* MINUTES, not seconds: u16 seconds capped the interval at 18h, and a slow-cycle node spends more
   of its budget on the receive window than on sensing. One-minute granularity is the whole range
   anyone wants -- nobody reaches for 6025 seconds over 100 minutes.
   This default deliberately MATCHES IOTDATA_NODE_RECEIVE_EVERY_S, and iotdata_node_runtime.h
   asserts that it does -- they disagreed before, so a node with a settings block listened every
   60s while one without listened every 6h, and the configured value was not the one anybody had
   read. It cannot be derived from it, because the cadence is declared in the later header. */
#ifndef IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M
#define IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M (6u * 60u) /* 6 hours, as IOTDATA_NODE_RECEIVE_EVERY_S */
#endif

/* THE ONE SETTING THAT CAN PUT A NODE BEYOND REACH. The receive window is the only way in, so an
   interval set too long over the air cannot be corrected over the air: it needs a visit with a
   programmer. The type now holds 45 days; policy stops at a week, which bounds a mistyped OTA to
   something you can wait out. 0 stays legal and means "never open a window" -- that is a decision
   someone makes on purpose, and it reads as one. */
#define IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX (7u * 24u * 60u) /* 10080 */

static inline bool iotdata_node_settings_interval_is_valid(const uint16_t minutes) {
    return minutes <= (uint16_t)IOTDATA_NODE_SETTINGS_INTERVAL_M_MAX;
}

/* THE SAME MISTAKE FROM THE OTHER END. The interval's cap stops a node being put out of reach; this
   one stops it being left awake. The window is receiver-on time out of a battery, and in seconds a
   slipped digit buys 18 hours of it where the type's own ceiling is the only other limit. An hour
   is past any real duty cycle -- a node that genuinely never sleeps sets receive_always and never
   consults this field at all.
 *
 * 0 IS NOT A DECISION HERE, unlike the interval's 0. On the wire 0 means "unstated", which a holder
   reads as the system default, so a node storing 0 advertises a window it will not actually be
   awake for. Refused rather than clamped, as everywhere else: a typo should not look accepted. */
#define IOTDATA_NODE_SETTINGS_WINDOW_S_MAX (60u * 60u) /* 3600 */

static inline bool iotdata_node_settings_window_is_valid(const uint16_t seconds) {
    return seconds > 0u && seconds <= (uint16_t)IOTDATA_NODE_SETTINGS_WINDOW_S_MAX;
}

/* Spread the startup burst over this window. A fleet that lost power together comes back together,
   and without this every node in it would announce itself in the same second. */
#ifndef IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP_BACKOFF_MS
#define IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP_BACKOFF_MS 30000u
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_settings_defaults(iotdata_node_settings_t *const s, const uint16_t station) {
    if (s) {
        *s = (iotdata_node_settings_t){
            .station = station,
            .window_s = (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_WINDOW_S,
            .interval_m = (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M,
            .offset_m = 0,
        };
        for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT && s->report_count < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; t++)
            if (iotdata_node_tlv_is_reportable(t)) {
                const bool startup = ((IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP >> t) & 1u) != 0u;
                const uint16_t period_s = (t == IOTDATA_NODE_TLV_STATUS) ? (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_PERIOD_STATUS_S : 0u;
                s->report[s->report_count++] = (iotdata_node_settings_report_t){
                    .subject = t,
                    .flags = (uint16_t)((startup ? IOTDATA_NODE_REPORT_AT_STARTUP : 0u) | ((period_s > 0u) ? IOTDATA_NODE_REPORT_ON_PERIOD : 0u)),
                    .period_s = period_s,
                    .change_s = 0,
                    .events = 0,
                };
            }
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* The snapshot, kept as the state layer's restore-to image AND as the answer to "what would this
   have been": the only way to put a value back to its default is to know the default and state it,
   so something has to be able to say what it is. */
__attribute__((unused)) static iotdata_node_settings_t _iotdata_node_settings_default;

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_SETTINGS_PIN_STATION  0x01u
#define IOTDATA_NODE_SETTINGS_PIN_WINDOW   0x02u
#define IOTDATA_NODE_SETTINGS_PIN_INTERVAL 0x04u
#define IOTDATA_NODE_SETTINGS_PIN_OFFSET   0x08u

__attribute__((unused)) static uint8_t _iotdata_node_settings_pin;
__attribute__((unused)) static uint32_t _iotdata_node_settings_pin_report; /* bit N = subject N's schedule */

static inline void iotdata_node_settings_pin(const uint8_t which) {
    _iotdata_node_settings_pin |= which;
}
static inline bool iotdata_node_settings_is_pinned(const uint8_t which) {
    return (_iotdata_node_settings_pin & which) != 0u;
}
static inline void iotdata_node_settings_pin_report(const uint8_t subject) {
    if (subject < 32u)
        _iotdata_node_settings_pin_report |= (uint32_t)1u << subject;
}
static inline bool iotdata_node_settings_report_is_pinned(const uint8_t subject) {
    return (subject < 32u) && (((_iotdata_node_settings_pin_report >> subject) & 1u) != 0u);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

typedef bool (*iotdata_node_settings_saver_fn)(const iotdata_node_settings_t *s);
__attribute__((unused)) static iotdata_node_settings_saver_fn _iotdata_node_settings_saver = NULL;
static inline void iotdata_node_settings_saver_attach(const iotdata_node_settings_saver_fn fn) {
    _iotdata_node_settings_saver = fn;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_settings_freeze(const iotdata_node_settings_t *const s) {
    if (s)
        _iotdata_node_settings_default = *s;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_settings_attach(iotdata_node_settings_t *const s, iotdata_node_state_t *const state) {
    if (!s || !state)
        return false;
    iotdata_node_settings_freeze(s);
    return iotdata_node_state_insert(state, IOTDATA_NODE_SETTINGS_STATE_TAG, IOTDATA_NODE_SETTINGS_STATE_VERSION, s, sizeof(*s), &_iotdata_node_settings_default);
}

static inline bool iotdata_node_settings_attach_as(iotdata_node_settings_t *const s, iotdata_node_state_t *const state, const uint32_t tag, iotdata_node_settings_t *const defaults) {
    if (!s || !state || !defaults)
        return false;
    *defaults = *s;
    return iotdata_node_state_insert(state, tag, IOTDATA_NODE_SETTINGS_STATE_VERSION, s, sizeof(*s), defaults);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline const iotdata_node_settings_report_t *iotdata_node_settings_report_find(const iotdata_node_settings_t *const s, const uint8_t subject) {
    if (!s)
        return NULL;
    for (uint8_t i = 0; i < s->report_count; i++)
        if (s->report[i].subject == subject)
            return &s->report[i];
    return NULL;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_settings_subject_ok(const uint8_t subject) {
    return iotdata_node_tlv_is_reportable(subject) || !iotdata_tlv_type_is_system(subject);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_settings_report_set(iotdata_node_settings_t *const s, const iotdata_node_settings_report_t *const r) {
    if (!s || !r || !iotdata_node_settings_subject_ok(r->subject))
        return false;
    for (uint8_t i = 0; i < s->report_count; i++)
        if (s->report[i].subject == r->subject) {
            s->report[i] = *r;
            return true;
        }
    if (s->report_count >= (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX)
        return false;
    s->report[s->report_count++] = *r;
    return true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint16_t iotdata_node_settings_station(const iotdata_node_settings_t *const s) {
    return s ? s->station : 0u;
}

static inline uint16_t _iotdata_node_settings_flags(const iotdata_node_settings_t *const s, const uint8_t subject) {
    const iotdata_node_settings_report_t *const r = iotdata_node_settings_report_find(s, subject);
    return r ? r->flags : 0u;
}

static inline bool iotdata_node_settings_at_startup(const iotdata_node_settings_t *const s, const uint8_t subject) {
    return (_iotdata_node_settings_flags(s, subject) & IOTDATA_NODE_REPORT_AT_STARTUP) != 0u;
}

static inline uint16_t iotdata_node_settings_period_s(const iotdata_node_settings_t *const s, const uint8_t subject) {
    const iotdata_node_settings_report_t *const r = iotdata_node_settings_report_find(s, subject);
    return (!r || (r->flags & IOTDATA_NODE_REPORT_ON_PERIOD) == 0u) ? 0u : r->period_s;
}

static inline uint16_t iotdata_node_settings_window_s(const iotdata_node_settings_t *const s) {
    return s ? s->window_s : 0u;
}

static inline uint32_t iotdata_node_settings_interval_s(const iotdata_node_settings_t *const s) {
    return s ? (uint32_t)s->interval_m * 60u : 0u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_settings_pack(iotdata_kvr_t *const kv, const iotdata_node_settings_t *const s, const uint8_t *const sel, const uint8_t sellen) {
    if (!kv || !s)
        return -1;
    bool want_station = (sellen == 0), want_report = (sellen == 0), want_receive = (sellen == 0);
    for (uint8_t i = 0; i < sellen; i++) {
        want_station = want_station || (sel[i] == IOTDATA_NODE_SETTINGS_STATION);
        want_report = want_report || (sel[i] == IOTDATA_NODE_SETTINGS_REPORT);
        want_receive = want_receive || (sel[i] == IOTDATA_NODE_SETTINGS_RECEIVE);
    }
    if (want_station)
        iotdata_kvr_add_u16(kv, IOTDATA_NODE_SETTINGS_STATION, s->station);
    if (want_report)
        for (uint8_t i = 0; i < s->report_count; i++) {
            uint8_t e[IOTDATA_NODE_SETTINGS_REPORT_SIZE];
            e[0] = s->report[i].subject;
            iotdata_node_settings_put_u16(e, 1, s->report[i].flags);
            iotdata_node_settings_put_u16(e, 3, s->report[i].period_s);
            iotdata_node_settings_put_u16(e, 5, s->report[i].change_s);
            iotdata_node_settings_put_u16(e, 7, s->report[i].events);
            iotdata_kvr_add(kv, IOTDATA_NODE_SETTINGS_REPORT, e, (uint8_t)sizeof(e));
        }
    if (want_receive) {
        uint8_t r[IOTDATA_NODE_SETTINGS_RECEIVE_SIZE];
        iotdata_node_settings_put_u16(r, 0, s->window_s);
        iotdata_node_settings_put_u16(r, 2, s->interval_m);
        iotdata_node_settings_put_u16(r, 4, s->offset_m);
        iotdata_kvr_add(kv, IOTDATA_NODE_SETTINGS_RECEIVE, r, (uint8_t)sizeof(r));
    }
    return kv->overflow ? -1 : (int)kv->len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_settings_apply(iotdata_node_settings_t *const s, const uint8_t *const kv, const size_t kvlen) {
    if (!s || !kv)
        return false;
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    bool changed = false;
    while (iotdata_kvr_next(kv, kvlen, &cur, &key, &val, &vlen)) {
        switch (key) {
        case IOTDATA_NODE_SETTINGS_STATION:
            if (vlen == 2) {
                const uint16_t want = iotdata_node_settings_get_u16(val, 0);
                if (want != s->station && want != 0u && want < IOTDATA_STATION_MAX && !iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION))
                    s->station = want, changed = true;
            }
            break;
        case IOTDATA_NODE_SETTINGS_REPORT:
            if (vlen == IOTDATA_NODE_SETTINGS_REPORT_SIZE) {
                const iotdata_node_settings_report_t r = {
                    .subject = val[0],
                    .flags = iotdata_node_settings_get_u16(val, 1),
                    .period_s = iotdata_node_settings_get_u16(val, 3),
                    .change_s = iotdata_node_settings_get_u16(val, 5),
                    .events = iotdata_node_settings_get_u16(val, 7),
                };
                const iotdata_node_settings_report_t *const had = iotdata_node_settings_report_find(s, r.subject);
                if ((!had || memcmp(had, &r, sizeof(r)) != 0) && !iotdata_node_settings_report_is_pinned(r.subject) && iotdata_node_settings_report_set(s, &r))
                    changed = true;
            }
            break;
        case IOTDATA_NODE_SETTINGS_RECEIVE:
            if (vlen == IOTDATA_NODE_SETTINGS_RECEIVE_SIZE) {
                const uint16_t w = iotdata_node_settings_get_u16(val, 0), i = iotdata_node_settings_get_u16(val, 2), o = iotdata_node_settings_get_u16(val, 4);
                if (w != s->window_s && iotdata_node_settings_window_is_valid(w) && !iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_WINDOW))
                    s->window_s = w, changed = true;
                if (i != s->interval_m && iotdata_node_settings_interval_is_valid(i) && !iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_INTERVAL))
                    s->interval_m = i, changed = true;
                if (o != s->offset_m && iotdata_node_settings_interval_is_valid(o) && !iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_OFFSET))
                    s->offset_m = o, changed = true;
            }
            break;
        default:
            break; /* unknown key: skipped, not fatal */
        }
    }
    return changed;
}

static inline bool iotdata_node_settings_persists(const iotdata_node_state_t *const state) {
    return _iotdata_node_settings_saver || state;
}

static inline bool iotdata_node_settings_commit(iotdata_node_settings_t *const s, iotdata_node_state_t *const state) {
    if (_iotdata_node_settings_saver)
        return _iotdata_node_settings_saver(s);
    return state && iotdata_node_state_flush(state);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_SETTINGS_KEY_PREFIX   "node-"
#define IOTDATA_NODE_SETTINGS_SCALAR_COUNT 4 /* station, window, interval, offset -- named below */
#define IOTDATA_NODE_SETTINGS_KEY_COUNT    (IOTDATA_NODE_SETTINGS_SCALAR_COUNT + 2 * IOTDATA_NODE_TLV_SYSTEM_COUNT)
#define IOTDATA_NODE_SETTINGS_KEY_MAX      64

static inline bool _iotdata_node_settings_cat(char *const out, const size_t size, size_t *const n, const char *add) {
    for (; *add != '\0'; add++) {
        if (*n + 1u >= size)
            return false;
        out[(*n)++] = *add;
    }
    out[*n] = '\0';
    return true;
}

static inline bool _iotdata_node_settings_u2a(uint32_t v, char *const out, const size_t size) {
    char rev[12];
    size_t n = 0;
    do {
        rev[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u && n < sizeof(rev));
    if (n + 1u > size)
        return false;
    for (size_t i = 0; i < n; i++)
        out[i] = rev[n - 1u - i];
    out[n] = '\0';
    return true;
}

static inline bool _iotdata_node_settings_a2u(const char *const t, uint32_t *const out) {
    const char *d = t;
    const bool hex = (d[0] == '0' && (d[1] | 0x20) == 'x');
    uint32_t v = 0;
    unsigned n = 0;
    for (d += hex ? 2 : 0; *d != '\0'; d++, n++) {
        uint32_t c;
        if (*d >= '0' && *d <= '9')
            c = (uint32_t)(*d - '0');
        else if (hex && (*d | 0x20) >= 'a' && (*d | 0x20) <= 'f')
            c = (uint32_t)((*d | 0x20) - 'a') + 10u;
        else
            return false;
        v = v * (hex ? 16u : 10u) + c;
    }
    *out = v;
    return n > 0;
}

static inline bool _iotdata_node_settings_a2b(const char *const t, bool *const out) {
    if (strcmp(t, "on") == 0 || strcmp(t, "true") == 0 || strcmp(t, "yes") == 0 || strcmp(t, "1") == 0)
        *out = true;
    else if (strcmp(t, "off") == 0 || strcmp(t, "false") == 0 || strcmp(t, "no") == 0 || strcmp(t, "0") == 0)
        *out = false;
    else
        return false;
    return true;
}

/* THE SCALAR SETTINGS, NAMED ONCE. These four strings are the config-file key (behind the node-
   prefix), the --argument and the console subcommand, so a rename cannot leave two vocabularies
   behind for one field.
 *
 * EACH CARRIES ITS UNIT, because the fields do not share one -- window is SECONDS while interval
   and offset are MINUTES -- and a file row has no column to put it in. `node-window = 300` is
   unreadable without the suffix and reads as five minutes or as five hours with equal confidence;
   `node-window-s = 300` cannot. It is the convention the gateway's own rows already follow. */
static inline const char *iotdata_node_settings_scalar_name(const int i) {
    static const char *const name[IOTDATA_NODE_SETTINGS_SCALAR_COUNT] = { "station", "window-s", "interval-m", "offset-m" };
    return (i >= 0 && i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT) ? name[i] : NULL;
}

static inline uint8_t _iotdata_node_settings_key_subject(const int i) {
    return (uint8_t)((i - IOTDATA_NODE_SETTINGS_SCALAR_COUNT) / 2);
}

static inline bool _iotdata_node_settings_key_is_startup(const int i) {
    return ((i - IOTDATA_NODE_SETTINGS_SCALAR_COUNT) % 2) == 0;
}

static inline bool iotdata_node_settings_key_name(const int i, char *const out, const size_t size) {
    if (!out || size == 0 || i < 0 || i >= IOTDATA_NODE_SETTINGS_KEY_COUNT)
        return false;
    size_t n = 0;
    out[0] = '\0';
    if (!_iotdata_node_settings_cat(out, size, &n, IOTDATA_NODE_SETTINGS_KEY_PREFIX))
        return false;
    if (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT)
        return _iotdata_node_settings_cat(out, size, &n, iotdata_node_settings_scalar_name(i));
    const uint8_t subject = _iotdata_node_settings_key_subject(i);
    const char *const name = iotdata_node_tlv_name(subject);
    if (!name || !iotdata_node_tlv_is_reportable(subject))
        return false;
    return _iotdata_node_settings_cat(out, size, &n, "report-") && _iotdata_node_settings_cat(out, size, &n, name) && _iotdata_node_settings_cat(out, size, &n, _iotdata_node_settings_key_is_startup(i) ? "-at-startup" : "-period-s");
}

static inline bool _iotdata_node_settings_same(const char *a, const char *b, const bool prefix) {
    while (*a != '\0' && *b != '\0' && (((*a | 0x20) == (*b | 0x20)) || ((*a == '_' || *a == '-') && (*b == '_' || *b == '-'))))
        a++, b++;
    return prefix ? (*b == '\0') : (*a == '\0' && *b == '\0');
}

/* One of the four by its bare name, or -1. The same spelling rules the config keys get: case and
   the -/_ difference do not matter, so a console typing window_s finds window-s. */
static inline int iotdata_node_settings_scalar_index(const char *const name) {
    if (!name)
        return -1;
    for (int i = 0; i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT; i++)
        if (_iotdata_node_settings_same(name, iotdata_node_settings_scalar_name(i), false))
            return i;
    return -1;
}

static inline int iotdata_node_settings_key_index(const char *const key) {
    if (!key)
        return -1;
    char name[IOTDATA_NODE_SETTINGS_KEY_MAX];
    for (int i = 0; i < IOTDATA_NODE_SETTINGS_KEY_COUNT; i++)
        if (iotdata_node_settings_key_name(i, name, sizeof(name)) && _iotdata_node_settings_same(key, name, false))
            return i;
    return -1;
}

static inline bool iotdata_node_settings_key_is_ours(const char *const key) {
    return key && _iotdata_node_settings_same(key, IOTDATA_NODE_SETTINGS_KEY_PREFIX, true);
}

static inline bool iotdata_node_settings_key_read(const iotdata_node_settings_t *const s, const int i, char *const out, const size_t size) {
    if (!s || !out || size == 0 || i < 0 || i >= IOTDATA_NODE_SETTINGS_KEY_COUNT)
        return false;
    if (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT)
        return _iotdata_node_settings_u2a((i == 0) ? s->station : (i == 1) ? s->window_s : (i == 2) ? s->interval_m : s->offset_m, out, size);
    const uint8_t subject = _iotdata_node_settings_key_subject(i);
    const iotdata_node_settings_report_t *const r = iotdata_node_settings_report_find(s, subject);
    if (!r)
        return false;
    if (_iotdata_node_settings_key_is_startup(i)) {
        size_t n = 0;
        out[0] = '\0';
        return _iotdata_node_settings_cat(out, size, &n, (r->flags & IOTDATA_NODE_REPORT_AT_STARTUP) ? "on" : "off");
    }
    if ((r->flags & IOTDATA_NODE_REPORT_ON_PERIOD) == 0u) {
        size_t n = 0;
        out[0] = '\0';
        return _iotdata_node_settings_cat(out, size, &n, "never"); /* a value, and it reads as one */
    }
    return _iotdata_node_settings_u2a(r->period_s, out, size);
}

static inline bool iotdata_node_settings_key_write(iotdata_node_settings_t *const s, const int i, const char *const text) {
    if (!s || !text || i < 0 || i >= IOTDATA_NODE_SETTINGS_KEY_COUNT)
        return false;
    uint32_t v = 0;
    if (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT) {
        if (!_iotdata_node_settings_a2u(text, &v) || v > 0xFFFFu)
            return false;
        if (i == 0 && !iotdata_station_is_assignable((uint16_t)v))
            return false;
        if (i == 0)
            s->station = (uint16_t)v;
        else if (i == 1) {
            if (!iotdata_node_settings_window_is_valid((uint16_t)v))
                return false;
            s->window_s = (uint16_t)v;
        } else if (i == 2) {
            if (!iotdata_node_settings_interval_is_valid((uint16_t)v))
                return false; /* refused, rather than clamped: a typo should not look accepted */
            s->interval_m = (uint16_t)v;
        } else {
            if (!iotdata_node_settings_interval_is_valid((uint16_t)v))
                return false;
            s->offset_m = (uint16_t)v;
        }
        return true;
    }
    const uint8_t subject = _iotdata_node_settings_key_subject(i);
    if (!iotdata_node_tlv_is_reportable(subject))
        return false;
    /* stated whole: start from what is already there, so setting one half keeps the other */
    const iotdata_node_settings_report_t *const cur = iotdata_node_settings_report_find(s, subject);
    iotdata_node_settings_report_t r = cur ? *cur : (iotdata_node_settings_report_t){ .subject = subject, .flags = 0, .period_s = 0, .change_s = 0, .events = 0 };
    r.subject = subject;
    if (_iotdata_node_settings_key_is_startup(i)) {
        bool on = false;
        if (!_iotdata_node_settings_a2b(text, &on))
            return false;
        r.flags = (uint16_t)(on ? (r.flags | IOTDATA_NODE_REPORT_AT_STARTUP) : (r.flags & (uint16_t)~IOTDATA_NODE_REPORT_AT_STARTUP));
    } else {
        if (strcmp(text, "never") == 0 || strcmp(text, "off") == 0)
            v = 0u;
        else if (!_iotdata_node_settings_a2u(text, &v) || v > 0xFFFFu)
            return false;
        r.period_s = (uint16_t)v;
        r.flags = (uint16_t)((r.period_s > 0u) ? (r.flags | IOTDATA_NODE_REPORT_ON_PERIOD) : (r.flags & (uint16_t)~IOTDATA_NODE_REPORT_ON_PERIOD));
    }
    return iotdata_node_settings_report_set(s, &r);
}

_Static_assert(IOTDATA_NODE_SETTINGS_PIN_STATION == (1u << 0) && IOTDATA_NODE_SETTINGS_PIN_WINDOW == (1u << 1) && IOTDATA_NODE_SETTINGS_PIN_INTERVAL == (1u << 2) && IOTDATA_NODE_SETTINGS_PIN_OFFSET == (1u << 3),
               "the scalar pin bits must match the scalar key indices");

static inline void iotdata_node_settings_key_pin(const int i) {
    if (i >= 0 && i < IOTDATA_NODE_SETTINGS_KEY_COUNT) {
        if (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT)
            iotdata_node_settings_pin((uint8_t)(1u << i)); /* STATION, WINDOW, INTERVAL, OFFSET, in order */
        else
            iotdata_node_settings_pin_report(_iotdata_node_settings_key_subject(i));
    }
}

static inline bool iotdata_node_settings_key_is_pinned(const int i) {
    if (i < 0 || i >= IOTDATA_NODE_SETTINGS_KEY_COUNT)
        return false;
    return (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT) ? iotdata_node_settings_is_pinned((uint8_t)(1u << i)) : iotdata_node_settings_report_is_pinned(_iotdata_node_settings_key_subject(i));
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_SETTINGS_H */
