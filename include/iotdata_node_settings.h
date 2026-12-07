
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
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <assert.h>
#include <stddef.h> /* offsetof: the station's position in the block is load-bearing, see below */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* How many subjects a node keeps a schedule for, and how many rules each one may carry. BOTH are
   dimensioning choices and neither is a protocol limit: the wire carries only the rules that exist,
   so N costs RAM alone.

   16 subjects: the ten system types seeded dense, plus six for a vendor's own -- 0x20..0x3E is a
   32-slot space and the four the old (SYSTEM_COUNT + 4) left were thin once a vendor TLV can carry
   rules at all. 32 is the honest ceiling and a build may say so; it costs 324 bytes at one rule and
   580 at two, which is the reason it is not the default.

   2 rules: enough for the shape that matters -- a subject reported at startup AND on a period, or
   two periods at two scopes -- and the protocol admits 8 for a build that wants them. */
#ifndef IOTDATA_NODE_SETTINGS_REPORT_MAX
#define IOTDATA_NODE_SETTINGS_REPORT_MAX 16
#endif
#ifndef IOTDATA_NODE_SETTINGS_RULES_MAX
#define IOTDATA_NODE_SETTINGS_RULES_MAX 2
#endif
/* THE OPERATOR'S FILTER ROWS, which is the lower half of the index space and nothing else -- the
   application's rows live in its own live table and are not policy. Sixteen matches the live table's
   own default (FILTER_MAX) so an operator who fills this cannot overflow that; a build that raises
   one should look at the other. */
#ifndef IOTDATA_NODE_SETTINGS_FILTER_MAX
#define IOTDATA_NODE_SETTINGS_FILTER_MAX 16
#endif

#define IOTDATA_NODE_SETTINGS_STATE_TAG     0x53455431u /* "SET1" */
/* THE STATION IS AT OFFSET ZERO AND MUST STAY THERE, because that is the entire mechanism by which a
   commissioned node survives a version bump of this block -- see _iotdata_node_settings_upgrade()
   below. It has been the first field in every revision this tree has ever shipped; the assertion is
   here so that stops being luck. Move it and the build fails, which is the cheapest place to find
   out: the alternative is finding out when a relay comes back as station 0x001. */
#define IOTDATA_NODE_SETTINGS_STATION_AT    0u
/* 3: the receive window became SECONDS. The layout did not move -- same offset, same width -- which
   is exactly why that one had to be bumped: the loader matches on tag, version and size, so without
   it every node already in the field restored a millisecond count as a second count.
   4: the report table became a list of RULES, and `window`, `interval` and `offset` left the block
   for RECEIVE's own rules -- a cadence is a rule's period and a window length is its scope, so the
   three scalars beside the table were the same facts said twice. The layout moves, so this bump is
   not optional; and as with 3, the block defaults, the station is the only thing in it that cannot
   be re-derived, and a commissioned node needs commissioning again. That is a visit.
   FIXED ONCE RATHER THAN EVERY TIME, 2026-12-07, and NOT the way the paragraph below proposed --
   which is kept as written because it is the argument that led here, not because it is the answer.
   A block that must never lose one particular field is not a peculiarity of SETTINGS, so the
   mechanism is general: iotdata_node_state_insert_upgrade() takes a function that is handed the
   OLD bytes and a block already holding this build's defaults, and carries across what is worth
   carrying. See _iotdata_node_settings_upgrade() below, which is this block's, and carries the
   station and nothing else. A separate state block would have rescued only the one field somebody
   thought of in advance; this rescues the next one too, and the version bump below becomes what it
   should always have been -- the loss of things that can be sent again in seconds.
   THE PROPOSAL AS IT STOOD: the station is the one field whose loss costs a visit,
   and it is the one field that will never change shape. It belongs in a state block of its OWN,
   under its own tag and a version of 1, so that no future layout change here can ever cost that
   visit again. Not done in this step -- it is a separate change and a better-reviewed one. */
#define IOTDATA_NODE_SETTINGS_STATE_VERSION 5u /* 5: the filter policy joined the block (2026-12-06) */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* ONE RULE: a trigger, a timing value where the trigger has one, and two subject-owned narrowings.
   See iotdata_node.h for the wire form and for what `scope` and `specific` mean per subject.
   trigger == IOTDATA_NODE_TRIGGER_NONE means "no rule here", which is why no count is needed
   anywhere: not in the record, which carries its own length, and not in the array below. */
typedef struct {
    uint8_t trigger;   /* IOTDATA_NODE_TRIGGER_*, exactly one */
    uint16_t period_m; /* ON_PERIOD: the cadence. ON_CHANGE: the floor. Otherwise unused. */
    uint16_t scope;    /* which part of the subject; the subject owns the vocabulary AND, where it
                          is a quantity at all, the unit -- RECEIVE's is SECONDS and is read only
                          through iotdata_node_settings_window_s() (E3) */
    uint16_t specific; /* a narrowing within that; likewise the subject's */
} iotdata_node_settings_rule_t;

typedef struct {
    uint8_t subject;
    iotdata_node_settings_rule_t rule[IOTDATA_NODE_SETTINGS_RULES_MAX];
} iotdata_node_settings_report_t;

/* The persisted image. Kept plain and flat: iotdata_node_state_insert() takes a pointer to the live
   struct, so this IS what lands in the datastore, and a layout change must bump the version.
   `report_count` is the OCCUPANCY of the array below -- how many subjects have an entry -- and is
   not the wire's TOTAL, which is a completeness marker for a split answer and merely happens to
   carry the same number. */
/* ONE FILTER ROW, AS POLICY. Deliberately NOT `filter_entry_t`: that one is the live table, owned by
   the application, and carries the automatic rows and the running block count as well. This is the
   operator's half alone -- the part that must survive a reboot -- so it is the part that lives in
   the persisted block. `action` is a `filter_action_t` value held as a byte, because this struct's
   layout is a storage format and an enum's width is not a promise.
   THIS HEADER DOES NOT INCLUDE iotdata_node_stations.h, and must not: settings sits below it. The
   application reads these rows out and applies them to its own table -- facts out, caller decides,
   the platform seam's own rule. */
typedef struct {
    uint8_t index;
    uint8_t action;
    uint16_t station;
} iotdata_node_settings_filter_t;

/* The persisted image. Kept plain and flat: iotdata_node_state_insert() takes a pointer to the live
   struct, so this IS what lands in the datastore, and a layout change must bump the version. */
typedef struct {
    uint16_t station;
    uint8_t report_count;
    iotdata_node_settings_report_t report[IOTDATA_NODE_SETTINGS_REPORT_MAX];
    uint8_t filter_count;
    iotdata_node_settings_filter_t filter[IOTDATA_NODE_SETTINGS_FILTER_MAX];
} iotdata_node_settings_t;

_Static_assert(offsetof(iotdata_node_settings_t, station) == IOTDATA_NODE_SETTINGS_STATION_AT, "the station must stay at offset 0: a version upgrade recovers it from there and nowhere else");
_Static_assert(sizeof(((iotdata_node_settings_t *)0)->station) == sizeof(uint16_t), "the station must stay a uint16_t: an upgrade reads exactly this many bytes out of the old block");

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

/* SETTINGS CHANGED, AND NOTHING BUT THIS MODULE KNOWS IT -- the module's half of the scheduler
 * contract, exactly as relay_node.h keeps `config_dirty`: this stores WHAT happened and the node
 * layer's tick turns it into one iotdata_node_schedule_changed() call with the pass's clock. The
 * WHEN is then SETTINGS' own ON_CHANGE rule, which is the recursion and is the point -- a manager
 * asks to be told when the schedule changes, by setting a rule in the schedule.
 *
 * Set wherever settings actually change, which is three choke points: report_set (every rule write
 * funnels there), and the station branches of apply() and key_write().
 *
 * A MASK OF SUBJECTS AND NOT A BOOLEAN, because the scheduler needs to know WHICH. Its timing state
 * is a parallel array indexed by a subject's POSITION in the report table, and a write REASSIGNS
 * the rules at those positions -- so a brand-new rule inherits the clock, the pending bit and the
 * spent-retry count of whatever rule used to sit there. Seen on the bench: a STATUS period written
 * down from six hours to two fired at once, because the slot still held a stamp from boot. New
 * instructions get a fresh clock, and that is what the mask is for.
 *
 * ONE MASK PER TRANSLATION UNIT, as the pins beside it already are. A simulator holding several
 * stations' settings in one binary would conflate them -- noted rather than solved, because nothing
 * multi-station is wired to the scheduler yet and the pins would have to move with it. */
#define IOTDATA_NODE_SETTINGS_DIRTY_STATION (1u << 31)

/* AND THE FILTER POLICY GETS ITS OWN BIT, for the station's reason: the low bits are SUBJECTS and go
   to iotdata_node_schedule_rules_changed(), so touching bit 3 for SETTINGS key 0x03 would tell the
   scheduler that SUBJECT 3's report rules had changed and reset CONTROL's clock on every filter
   write. The filter policy is not a report rule and has no schedule; a consumer that wants to know
   it moved tests this bit.
   THE COST, STATED: a proprietary subject numbered 30 would collide with it, exactly as one
   numbered 31 or above already folds onto the station bit. Nothing numbers one that high today. */
#define IOTDATA_NODE_SETTINGS_DIRTY_FILTER  (1u << 30)

__attribute__((unused)) static uint32_t _iotdata_node_settings_dirty;

static inline void _iotdata_node_settings_touch(const uint8_t subject) {
    _iotdata_node_settings_dirty |= (subject < 31u) ? ((uint32_t)1u << subject) : IOTDATA_NODE_SETTINGS_DIRTY_STATION;
}

/* NOT A SUBJECT, so not through the function above: see DIRTY_FILTER. */
static inline void _iotdata_node_settings_touch_filter(void) {
    _iotdata_node_settings_dirty |= IOTDATA_NODE_SETTINGS_DIRTY_FILTER;
}

/* READ AND CLEAR, because a notification taken twice is a report sent twice. 0 means nothing moved. */
static inline uint32_t iotdata_node_settings_dirty_take(void) {
    const uint32_t was = _iotdata_node_settings_dirty;
    _iotdata_node_settings_dirty = 0u;
    return was;
}

/* SEEDED DENSE, as before: every reportable subject gets an entry, which is what makes "nothing was
   configured" and "configured to report never" the same unambiguous thing. An entry with no rules is
   that second answer, and costs two bytes on the wire rather than nine.
 *
 * THE DEFAULT SCHEDULE IS EXACTLY WHAT IT WAS, expressed in the new shape -- VERSION and VARIANT at
 * startup, STATUS on its six-hour period, and the receive window opening on the same six hours for
 * the same five seconds. The three scalars that used to sit beside the table are now RECEIVE's own
 * rule: its period IS how often the window opens, because advertising and opening are one event, and
 * its scope IS how long the window stays open. */
static inline void iotdata_node_settings_defaults(iotdata_node_settings_t *const s, const uint16_t station) {
    assert(s);
    *s = (iotdata_node_settings_t){ .station = station };
    /* SEEDING IS NOT A CHANGE. The records below are written straight into the array rather than
    through report_set, so nothing sets the flag -- said explicitly because it would be a
    startup SETTINGS report on every boot if it ever stopped being true. */
    _iotdata_node_settings_dirty = 0u;
    for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT && s->report_count < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; t++)
        if (iotdata_node_tlv_is_reportable(t)) {
            iotdata_node_settings_report_t *const r = &s->report[s->report_count++];
            r->subject = t;
            uint8_t n = 0;
            if (((IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP >> t) & 1u) && n < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
                r->rule[n++] = (iotdata_node_settings_rule_t){
                    .trigger = IOTDATA_NODE_TRIGGER_AT_STARTUP,
                    /* VARIANT AT STARTUP IS THE IDS AND NOT THE WHOLE SUITE, and this is the one
                    place that decision now lives. VARIANT's unqualified answer became EVERYTHING on
                    2026-12-03 -- every flavour of every variant, which for a nine-variant suite is
                    27 pairs and THREE FRAMES at 2.4kbps, on every boot. The old ids-only default was
                    hidden in the meaning of silence, where a rule could not override it; it is now
                    a SCOPE, where a manager can widen it and can see that it was narrowed. Keeping
                    the boot burst at one frame was the whole point of that old default, so the
                    behaviour is unchanged -- only the place it is stated. */
                    .scope = (t == IOTDATA_NODE_TLV_VARIANT) ? IOTDATA_NODE_SCOPE_WINDOW(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, IOTDATA_NODE_VARIANT_INDEX_ALL), 0x01u) : 0u,
                };
            if (t == IOTDATA_NODE_TLV_STATUS && n < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
                r->rule[n++] = (iotdata_node_settings_rule_t){
                    .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD,
                    .period_m = (uint16_t)(IOTDATA_NODE_SETTINGS_DEFAULT_PERIOD_STATUS_S / IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S),
                };
            /* STATUS ON CHANGE, NARROWED TO ONE FACT. "Report STATUS when it changes" is not a sentence
            anybody means -- an uptime and a packet count change continuously -- so the rule names
            the fact: the persistence health, which is a threshold and which nothing read until
            something had already been lost. Scoped to the node's own scalars, since that is the
            group the byte lives in, and floored at a minute so a store flapping cannot become a
            transmitter. See STATUS's `specific` vocabulary in iotdata_node.h. */
            if (t == IOTDATA_NODE_TLV_STATUS && n < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
                r->rule[n++] = (iotdata_node_settings_rule_t){
                    .trigger = IOTDATA_NODE_TRIGGER_ON_CHANGE,
                    .period_m = 1u,
                    .scope = (uint16_t)IOTDATA_NODE_STATUS_SCOPE_NODE,
                    .specific = (uint16_t)IOTDATA_NODE_STATUS_SPECIFIC_PERSIST,
                };
            /* SETTINGS ON CHANGE, which is the recursion and is deliberate: a manager asks to be told
            when the schedule moves by putting a rule in the schedule. It is how a console write or a
            `node-` config row becomes visible to a manager that was not the one making it. No floor:
            settings change rarely and the answer matters immediately. */
            if (t == IOTDATA_NODE_TLV_SETTINGS && n < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
                r->rule[n++] = (iotdata_node_settings_rule_t){ .trigger = IOTDATA_NODE_TRIGGER_ON_CHANGE };
            /* CONFIG ON CHANGE, which is not a new default but an old behaviour finally said out loud:
            relay_node.h carried a `config_dirty` flag and emitted CONFIG the moment it was set, in a
            branch beside its own scheduler. A floor of zero is what that branch did -- report on the
            next pass -- and a manager that wants it rate-limited now has somewhere to say so.
            *
            * SCOPED TO THE ROWS THE WRITE TOUCHED, which is the cheapest real use of a scope in the
            tree and costs nothing to arrange: IOTDATA_NODE_CONFIG_SCOPE_WRITTEN and
            iotdata_node_config_encode_written() both already exist, and the ASKED path -- the answer
            to a write -- already uses them. Without it an unprompted change report is the WHOLE
            table: on this relay 54 rows, which needs PARTIAL and several frames at 2.4kbps, to say
            that one row moved. With it the report is the rows that moved. */
            if (t == IOTDATA_NODE_TLV_CONFIG && n < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
                r->rule[n++] = (iotdata_node_settings_rule_t){
                    .trigger = IOTDATA_NODE_TRIGGER_ON_CHANGE,
                    .scope = (uint16_t)IOTDATA_NODE_CONFIG_SCOPE_WRITTEN,
                };
            if (t == IOTDATA_NODE_TLV_RECEIVE && n < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
                r->rule[n++] = (iotdata_node_settings_rule_t){
                    .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD,
                    .period_m = (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M,
                    .scope = (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_WINDOW_S,
                };
        }
}

/* The periodic STATUS default is stated in SECONDS and consumed in MINUTES, so it has to divide.
   An override that does not is a mistake the build should name rather than silently round. */
_Static_assert((IOTDATA_NODE_SETTINGS_DEFAULT_PERIOD_STATUS_S % 60u) == 0u, "IOTDATA_NODE_SETTINGS_DEFAULT_PERIOD_STATUS_S must be a whole number of minutes");

// -----------------------------------------------------------------------------------------------------------------------------------------

/* The snapshot, kept as the state layer's restore-to image AND as the answer to "what would this
   have been": the only way to put a value back to its default is to know the default and state it,
   so something has to be able to say what it is. */
__attribute__((unused)) static iotdata_node_settings_t _iotdata_node_settings_default;

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE DIAGNOSTICS SEAM -- no-opped here, defined by iotdata_node_diagnostics_node.h when an app
   includes that BEFORE this header. See it for why this is a macro and not a function pointer. */
#ifndef IOTDATA_NODE_DIAG_SETTINGS
#define IOTDATA_NODE_DIAG_SETTINGS(...) ((void)0)
#define _IOTDATA_NODE_DIAG_DEFAULTED    1
#endif

/* ONE SCALAR, ONE PIN BIT, and the assert below is what keeps that true.
 *
 * PIN_WINDOW (0x02), PIN_INTERVAL (0x04) and PIN_OFFSET (0x08) were deleted 2026-12-04: version 4
 * of the block (see its own note above) turned the report table into a list of RULES and `window`,
 * `interval` and `offset` left for RECEIVE's own rule -- the scalars went and their pin bits
 * stayed. Nothing set them and nothing consulted them: settings_apply() handles STATION and REPORT
 * and asks is_pinned() about PIN_STATION alone, so a caller who wrote settings_pin(PIN_WINDOW) and
 * believed the window was now immutable had protected nothing. The window is
 * rule_of(RECEIVE, ON_PERIOD)->scope, and what protects it is pin_report(TLV_RECEIVE).
 * doc/node.md finding 30; the general form is finding 11's -- a guard behind a flag nobody sets. */
#define IOTDATA_NODE_SETTINGS_PIN_STATION 0x01u

__attribute__((unused)) static uint8_t _iotdata_node_settings_pin;
__attribute__((unused)) static uint32_t _iotdata_node_settings_pin_report; /* bit N = subject N's schedule */

static inline void iotdata_node_settings_pin(const uint8_t which) {
    _iotdata_node_settings_pin |= which;
}
static inline bool iotdata_node_settings_is_pinned(const uint8_t which) {
    return (_iotdata_node_settings_pin & which) != 0;
}
static inline void iotdata_node_settings_pin_report(const uint8_t subject) {
    if (subject < 32u)
        _iotdata_node_settings_pin_report |= (uint32_t)1u << subject;
}
static inline bool iotdata_node_settings_report_is_pinned(const uint8_t subject) {
    return (subject < 32u) && (((_iotdata_node_settings_pin_report >> subject) & 1u));
}

// -----------------------------------------------------------------------------------------------------------------------------------------

typedef bool (*iotdata_node_settings_saver_fn)(const iotdata_node_settings_t *s);
__attribute__((unused)) static iotdata_node_settings_saver_fn _iotdata_node_settings_saver = NULL;
static inline void iotdata_node_settings_saver_attach(const iotdata_node_settings_saver_fn fn) {
    _iotdata_node_settings_saver = fn;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_settings_freeze(const iotdata_node_settings_t *const s) {
    assert(s);
    _iotdata_node_settings_default = *s;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE ONE FIELD WORTH A MIGRATION, and the worked example of how this block is upgraded.
 *
 * Every other thing in here can be re-derived: a reporting cadence is sent again, a filter row is
 * set again, both over the air and in seconds. The STATION cannot, and not because it is precious --
 * because it is this node's ADDRESS. A node that comes back on the default station does not answer
 * to the identity every downlink is addressed to, so the channel an operator would use to fix it is
 * the thing that just broke. That is the difference between a command and a visit, and it is the
 * whole reason this function exists.
 *
 * SO IT READS THE FIRST TWO BYTES AND NOTHING ELSE. There is no old struct here and there must not
 * be: the saved block may have been written by any version this tree has shipped, and the next bump
 * replaces the flat struct with a record image entirely. What survives all of that is the station's
 * OFFSET, which is zero, asserted at the top of this file -- so the only assumption made about a
 * stranger's bytes is the one the build refuses to let anybody break.
 *
 * AND IT IS CHECKED, because this is a flash part speaking. A station must be assignable to be
 * worth taking: zero is "never commissioned" and the reserved top of the range is not an identity.
 * Anything else and the default stands -- a node on a station that was never its own is worse off
 * than a node that has to be re-commissioned, since it would answer to somebody else's name.
 *
 * IDEMPOTENT, as the contract requires: it reads, validates and assigns, and running it again on the
 * same bytes assigns the same value. It runs on every boot until the tick has rewritten the image. */
static inline bool _iotdata_node_settings_upgrade(void *const data, const uint16_t size, const void *const old, const uint16_t old_size, const uint16_t old_version) {
    (void)old_version; /* every version so far has carried the station in the same two bytes */
    if (data == NULL || old == NULL || size < sizeof(iotdata_node_settings_t) || old_size < sizeof(uint16_t))
        return false;
    uint16_t station = 0;
    memcpy(&station, (const uint8_t *)old + IOTDATA_NODE_SETTINGS_STATION_AT, sizeof(station));
    if (station == 0u || station > IOTDATA_STATION_ASSIGNABLE_MAX)
        return false; /* never commissioned, or not a station an installer could have assigned */
    ((iotdata_node_settings_t *)data)->station = station;
    return true;
}

static inline bool iotdata_node_settings_attach(iotdata_node_settings_t *const s, iotdata_node_state_t *const state) {
    assert(s);
    if (state) {
        iotdata_node_settings_freeze(s);
        return iotdata_node_state_insert_upgrade(state, IOTDATA_NODE_SETTINGS_STATE_TAG, IOTDATA_NODE_SETTINGS_STATE_VERSION, s, sizeof(*s), &_iotdata_node_settings_default, _iotdata_node_settings_upgrade);
    }
    return false;
}

static inline bool iotdata_node_settings_attach_as(iotdata_node_settings_t *const s, iotdata_node_state_t *const state, const uint32_t tag, iotdata_node_settings_t *const defaults) {
    assert(s);
    if (state && defaults) {
        *defaults = *s;
        return iotdata_node_state_insert_upgrade(state, tag, IOTDATA_NODE_SETTINGS_STATE_VERSION, s, sizeof(*s), defaults, _iotdata_node_settings_upgrade);
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline const iotdata_node_settings_report_t *iotdata_node_settings_report_find(const iotdata_node_settings_t *const s, const uint8_t subject) {
    assert(s);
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

/* IS THIS RECORD WHAT THE SUBJECT ALREADY HOLDS -- compared FIELD BY FIELD and never by memcmp: a
   rule is 8 bytes in RAM against 7 on the wire because of the pad byte after `trigger`, padding is
   indeterminate, and a struct compare would report a change that is not one. Used by both the
   writers, which want the answer for different reasons: apply() to decide whether to commit, and
   report_set() to decide whether anything was dirtied. */
static inline bool _iotdata_node_settings_report_same(const iotdata_node_settings_t *const s, const iotdata_node_settings_report_t *const r) {
    assert(s);
    if (r) {
        const iotdata_node_settings_report_t *const had = iotdata_node_settings_report_find(s, r->subject);
        if (had) {
            for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; i++) {
                if (had->rule[i].trigger != r->rule[i].trigger)
                    return false;
                if (had->rule[i].trigger == IOTDATA_NODE_TRIGGER_NONE)
                    break; /* nothing after a NONE rule says anything, so nothing after it can differ */
                if (had->rule[i].period_m != r->rule[i].period_m || had->rule[i].scope != r->rule[i].scope || had->rule[i].specific != r->rule[i].specific)
                    return false;
            }
            return true;
        }
    }
    return false;
}

static inline bool iotdata_node_settings_report_set(iotdata_node_settings_t *const s, const iotdata_node_settings_report_t *const r) {
    assert(s);
    if (r && iotdata_node_settings_subject_ok(r->subject)) {
        /* AN IDEMPOTENT WRITE IS NOT A CHANGE, and saying so here rather than in each caller is what
        keeps a console write of the value already there from flushing the store, reporting itself
        over the air, and resetting the subject's clock. */
        if (_iotdata_node_settings_report_same(s, r))
            return true;
        for (uint8_t i = 0; i < s->report_count; i++)
            if (s->report[i].subject == r->subject) {
                s->report[i] = *r;
                _iotdata_node_settings_touch(r->subject);
                return true;
            }
        if (s->report_count < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX) {
            s->report[s->report_count++] = *r;
            _iotdata_node_settings_touch(r->subject);
            return true;
        }
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint16_t iotdata_node_settings_station(const iotdata_node_settings_t *const s) {
    assert(s);
    return s->station;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// READING THE RULES
//
// `rule_at` is deliberately public, and it is the one place the scheduler's semantics-free match has
// to give way: a `specific` that is a THRESHOLD or a LEVEL cannot be compared generically, so the
// MODULE reads its own rule and does the comparison where the meaning is. Everything else about a
// rule the scheduler can handle without knowing what any of it means.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* How many rules a subject actually carries. Stops at the first NONE, which is also what the wire
   does, so the two cannot disagree about where a list ends. */
static inline uint8_t iotdata_node_settings_rule_count(const iotdata_node_settings_t *const s, const uint8_t subject) {
    assert(s);
    const iotdata_node_settings_report_t *const r = iotdata_node_settings_report_find(s, subject);
    uint8_t n = 0;
    if (r)
        while (n < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX && r->rule[n].trigger != IOTDATA_NODE_TRIGGER_NONE)
            n++;
    return n;
}

static inline const iotdata_node_settings_rule_t *iotdata_node_settings_rule_at(const iotdata_node_settings_t *const s, const uint8_t subject, const uint8_t i) {
    assert(s);
    const iotdata_node_settings_report_t *const r = iotdata_node_settings_report_find(s, subject);
    return (r && i < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX && r->rule[i].trigger != IOTDATA_NODE_TRIGGER_NONE) ? &r->rule[i] : NULL;
}

/* The first rule of a given trigger, or NULL. Most questions about a subject are this question. */
static inline const iotdata_node_settings_rule_t *iotdata_node_settings_rule_of(const iotdata_node_settings_t *const s, const uint8_t subject, const uint8_t trigger) {
    assert(s);
    for (uint8_t i = 0; i < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; i++) {
        const iotdata_node_settings_rule_t *const r = iotdata_node_settings_rule_at(s, subject, i);
        if (!r)
            break;
        if (r->trigger == trigger)
            return r;
    }
    return NULL;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE OLD QUESTIONS, ANSWERED FROM THE NEW SHAPE
//
// These four are what every application and both node modules already call, and they are kept so
// that the storage can change underneath them without five applications changing in the same step.
// They are NOT the long-term interface: the scheduler replaces the first two outright, and the
// second two go when RECEIVE's cadence is read from its rule directly. Removing them is the last
// step of this work, not the first.
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_settings_at_startup(const iotdata_node_settings_t *const s, const uint8_t subject) {
    assert(s);
    return iotdata_node_settings_rule_of(s, subject, IOTDATA_NODE_TRIGGER_AT_STARTUP) != NULL;
}

/* SECONDS, because that is what the callers expect; the rule holds minutes. */
static inline uint16_t iotdata_node_settings_period_s(const iotdata_node_settings_t *const s, const uint8_t subject) {
    assert(s);
    const iotdata_node_settings_rule_t *const r = iotdata_node_settings_rule_of(s, subject, IOTDATA_NODE_TRIGGER_ON_PERIOD);
    /* u16 seconds tops out at 18.2h where the rule holds 45 days, so a long cadence saturates here
       rather than wrapping. The callers of this are being replaced by the scheduler, which reads
       the rule and has no such ceiling. */
    return r ? (r->period_m > 1092u) ? 65520u : (uint16_t)(r->period_m * (uint16_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S) : 0u;
}

/* RECEIVE's rule IS the window: its period is how often the window opens, its scope is how long it
   stays open. Nothing beside the report table holds either any more.
   AND THIS IS THE ONLY SANCTIONED ROUTE TO IT, which is E3's other half: `scope` is a u16 whose
   meaning and whose UNIT both belong to the subject, so the one subject where it is SECONDS reads
   it through a name that says so. Code that reaches for `.scope` and means a window is code that
   will one day be handed a bitmask. */
static inline uint16_t iotdata_node_settings_window_s(const iotdata_node_settings_t *const s) {
    assert(s);
    const iotdata_node_settings_rule_t *const r = iotdata_node_settings_rule_of(s, IOTDATA_NODE_TLV_RECEIVE, IOTDATA_NODE_TRIGGER_ON_PERIOD);
    return r ? r->scope : 0u;
}

/* WHAT THE WINDOW IS FOR: the same RECEIVE rule's `specific`, which for this subject is a bitmask
   over CONTENT's KIND vocabulary (U2, TABLE 2b). 0 is "anything", which is what every node says
   until a manager writes it something narrower -- and a narrower one is the system-management
   lever: firmware on the six-hourly rule, thumbnails on an hourly one, two rules, two masks.
   PER RULE, which is the whole point: a mask on the subject rather than on the rule could only say
   one thing about every window the node ever opens. */
static inline uint16_t iotdata_node_settings_kinds(const iotdata_node_settings_t *const s) {
    assert(s);
    const iotdata_node_settings_rule_t *const r = iotdata_node_settings_rule_of(s, IOTDATA_NODE_TLV_RECEIVE, IOTDATA_NODE_TRIGGER_ON_PERIOD);
    return r ? r->specific : (uint16_t)IOTDATA_CONTENT_KINDS_ANY;
}

static inline uint32_t iotdata_node_settings_interval_s(const iotdata_node_settings_t *const s) {
    assert(s);
    const iotdata_node_settings_rule_t *const r = iotdata_node_settings_rule_of(s, IOTDATA_NODE_TLV_RECEIVE, IOTDATA_NODE_TRIGGER_ON_PERIOD);
    return r ? (uint32_t)r->period_m * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S : 0u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* HOW MANY SUBJECT RECORDS THIS ANSWER HAS, which is what TOTAL carries. Counted rather than taken
   from report_count because a scoped read answers about fewer. */
static inline uint8_t _iotdata_node_settings_total(const iotdata_node_settings_t *const s) {
    assert(s);
    uint8_t n = 0;
    for (uint8_t i = 0; i < s->report_count; i++)
        if (iotdata_node_settings_rule_count(s, s->report[i].subject) > 0u)
            n++;
    return n;
}

/* `sel` is the existing selector: no entries means everything, otherwise the SETTINGS keys asked
   for. A SUBJECT selector would be the natural extension and is not here yet.
 *
 * A SUBJECT WITH NO RULES IS NOT SENT. A read states what is scheduled, and a subject absent from a
   read has nothing scheduled -- the same conclusion the two-byte empty record would give, for two
   bytes less. The empty record exists for WRITES, where absence means "leave it alone" and only an
   explicit empty can mean "make it none". */
static inline int iotdata_node_settings_encode(const iotdata_node_settings_t *const s, iotdata_kvr_t *const kv, const uint8_t *const sel, const uint8_t sellen) {
    if (s && kv) {
        bool want_station = (sellen == 0), want_report = (sellen == 0), want_filter = (sellen == 0);
        for (uint8_t i = 0; i < sellen; i++) {
            want_station = want_station || (sel[i] == IOTDATA_NODE_SETTINGS_STATION);
            want_report = want_report || (sel[i] == IOTDATA_NODE_SETTINGS_REPORT);
            want_filter = want_filter || (sel[i] == IOTDATA_NODE_SETTINGS_FILTER);
        }
        if (want_station)
            iotdata_kvr_add_u16(kv, IOTDATA_NODE_SETTINGS_STATION, s->station);
        if (want_report) {
            /* FIRST, and in every TLV of a split answer: a total that arrives only in the fragment that
            got lost cannot report its own loss. */
            iotdata_kvr_add_u8(kv, IOTDATA_NODE_SETTINGS_TOTAL, _iotdata_node_settings_total(s));
            for (uint8_t i = 0; i < s->report_count; i++) {
                const iotdata_node_settings_report_t *const r = &s->report[i];
                const uint8_t n = iotdata_node_settings_rule_count(s, r->subject);
                if (n) {
                    uint8_t e[IOTDATA_NODE_SETTINGS_REPORT_HEAD + IOTDATA_NODE_SETTINGS_RULES_MAX * IOTDATA_NODE_SETTINGS_RULE_SIZE];
                    size_t at = 0;
                    e[at++] = r->subject;
                    for (uint8_t j = 0; j < n; j++) {
                        e[at++] = r->rule[j].trigger;
                        iotdata_node_settings_put_u16(e, at, r->rule[j].period_m), at += 2u;
                        iotdata_node_settings_put_u16(e, at, r->rule[j].scope), at += 2u;
                        iotdata_node_settings_put_u16(e, at, r->rule[j].specific), at += 2u;
                    }
                    iotdata_kvr_add(kv, IOTDATA_NODE_SETTINGS_REPORT, e, (uint8_t)at);
                }
            }
        }
        /* THE OPERATOR'S ROWS ONLY, and there is no total: a FILTER record is one row and an entry
           carries its own address, so a reader that lost one has lost a row it can ask for by index
           rather than a fragment it cannot identify. The application's rows (index >= 0x80) are
           never here -- they are STATUS's, where they are observation; reporting them as settings
           would let a read-modify-write turn what a node LEARNED into policy it must now keep. */
        if (want_filter)
            for (uint8_t i = 0; i < s->filter_count; i++) {
                uint8_t e[IOTDATA_NODE_SETTINGS_FILTER_ENTRY_SIZE];
                e[0] = s->filter[i].index;
                iotdata_node_settings_put_u16(e, 1, s->filter[i].station);
                e[3] = s->filter[i].action;
                iotdata_kvr_add(kv, IOTDATA_NODE_SETTINGS_FILTER, e, (uint8_t)sizeof(e));
            }
        if (!kv->overflow)
            return (int)kv->len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHAT A RULE MAY SAY. Refused rather than clamped, as everywhere in this header: a typo should not
   come back looking accepted. The period's cap is the interval's -- a week -- because for RECEIVE
   that IS the interval and it is the one setting that can put a node beyond reach; for every other
   subject it is merely generous. A window is validated only where it means one. */
static inline bool _iotdata_node_settings_rule_is_valid(const uint8_t subject, const iotdata_node_settings_rule_t *const r) {
    if (r) {
        if (r->trigger == IOTDATA_NODE_TRIGGER_NONE)
            return false;
        if (r->trigger == IOTDATA_NODE_TRIGGER_ON_PERIOD || r->trigger == IOTDATA_NODE_TRIGGER_ON_CHANGE)
            if (!iotdata_node_settings_interval_is_valid(r->period_m))
                return false;
        /* RECEIVE's scope is a window length, and 0 would advertise a window the node is not awake for:
        on the wire 0 means "unstated", which a holder reads as the system default. */
        if (subject == IOTDATA_NODE_TLV_RECEIVE && r->trigger == IOTDATA_NODE_TRIGGER_ON_PERIOD)
            if (!iotdata_node_settings_window_is_valid(r->scope))
                return false;
        return true;
    }
    return false;
}

/* One subject's rules, replacing whatever it had. An empty list is a legitimate assignment and
   means "this subject now reports never"; it is the only way to say that, since leaving the subject
   out of a write means "do not touch it". */
static inline bool iotdata_node_settings_rules_set(iotdata_node_settings_t *const s, const uint8_t subject, const iotdata_node_settings_rule_t *const rules, const uint8_t n) {
    /* `rules` MAY BE NULL ONLY WITH n == 0, which is the documented way to say "reports never".
       With a count it is indexed, and `&rules[i]` on a NULL pointer is undefined before
       _rule_is_valid ever gets a chance to refuse it. */
    assert(s);
    if ((rules || n == 0u) && iotdata_node_settings_subject_ok(subject) && n <= (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX) {
        for (uint8_t i = 0; i < n; i++)
            if (!_iotdata_node_settings_rule_is_valid(subject, &rules[i]))
                return false;
        iotdata_node_settings_report_t fresh = { .subject = subject };
        for (uint8_t i = 0; i < n; i++)
            fresh.rule[i] = rules[i];
        return iotdata_node_settings_report_set(s, &fresh);
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE FILTER POLICY: the operator's rows, addressed by index
//
// `_set` returns 1 when something moved, 0 when the row already said exactly this, and -1 when the
// table is full and this is a row it does not already hold -- three answers because the caller
// reports all three differently and "false" would conflate a refusal with a no-op.
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int _iotdata_node_settings_filter_locate(const iotdata_node_settings_t *const s, const uint8_t index) {
    for (uint8_t i = 0; i < s->filter_count; i++)
        if (s->filter[i].index == index)
            return (int)i;
    return -1;
}

static inline int _iotdata_node_settings_filter_set(iotdata_node_settings_t *const s, const uint8_t index, const uint16_t station, const uint8_t action) {
    int at = _iotdata_node_settings_filter_locate(s, index);
    if (at >= 0 && s->filter[at].station == station && s->filter[at].action == action)
        return 0; /* idempotent: say so, so an unchanged write does not flush the store */
    if (at < 0) {
        if (s->filter_count >= (uint8_t)IOTDATA_NODE_SETTINGS_FILTER_MAX)
            return -1;
        at = (int)s->filter_count++;
    }
    s->filter[at].index = index;
    s->filter[at].station = station;
    s->filter[at].action = action;
    return 1;
}

/* REMOVE BY INDEX, closing the gap with the last row. The ORDER of these rows is not meaningful --
   each carries its own address -- so swapping the tail in is free, and a reader that wanted them
   sorted would sort them. */
static inline bool _iotdata_node_settings_filter_drop(iotdata_node_settings_t *const s, const uint8_t index) {
    const int at = _iotdata_node_settings_filter_locate(s, index);
    if (at < 0)
        return false;
    s->filter[at] = s->filter[s->filter_count - 1u];
    s->filter_count--;
    return true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* READ THEM OUT -- which is how an application gets the policy into its own live filter table. This
   header does NOT reach into that table: it hands over facts and the caller applies them, because a
   node header that knew about `filter_t` would be a platform header depending on one above it. */
static inline uint8_t iotdata_node_settings_filter_count(const iotdata_node_settings_t *const s) {
    assert(s);
    return s->filter_count;
}

static inline const iotdata_node_settings_filter_t *iotdata_node_settings_filter_at(const iotdata_node_settings_t *const s, const uint8_t i) {
    assert(s);
    return (i < s->filter_count) ? &s->filter[i] : NULL;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_settings_apply(iotdata_node_settings_t *const s, const uint8_t *const kv, const size_t kvlen) {
    assert(s);
    bool changed = false;
    if (kv) {
        size_t cur = 0;
        uint8_t key, vlen;
        const uint8_t *val;
        while (iotdata_kvr_next(kv, kvlen, &cur, &key, &val, &vlen)) {
            switch (key) {
            case IOTDATA_NODE_SETTINGS_STATION:
                if (vlen == 2) {
                    const uint16_t want = iotdata_node_settings_get_u16(val, 0);
                    if (want != s->station && want && want < IOTDATA_STATION_MAX && !iotdata_node_settings_is_pinned(IOTDATA_NODE_SETTINGS_PIN_STATION)) {
                        s->station = want;
                        changed = true;
                        _iotdata_node_settings_touch(31u);
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_APPLY, 0, 0, want, IOTDATA_NODE_BB_ND_OK);
                    }
                    /* AND THE THREE WAYS IT CAN NOT HAPPEN, which outside this record are
                       indistinguishable from each other and from a frame that never arrived: it was
                       already our station, it was out of range, or a pin refused it. The last of
                       those is the one that silently moves a node's identity when it is MISSING
                       (see §1.9's pinning group), so it is worth being able to see working. */
                    else if (want == s->station)
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_SAME, 0, 0, want, IOTDATA_NODE_BB_ND_OK);
                    else if (!want || want >= IOTDATA_STATION_MAX)
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, 0, 0, want, IOTDATA_NODE_BB_ND_INVALID);
                    else
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, 0, 0, want, IOTDATA_NODE_BB_ND_PINNED);
                }
                break;
            case IOTDATA_NODE_SETTINGS_REPORT: {
                /* [subject][rules...], each rule RULE_SIZE bytes unless its trigger is NONE, which is
                1. SEVEN on the wire and eight in RAM, which is the whole reason that constant is
                named for the wire: eight parses a single rule by luck and misreads every list. The
                walk is the wire's own, so a sender that left a hole in its array costs a byte and
                nothing else. */
                if (vlen >= IOTDATA_NODE_SETTINGS_REPORT_HEAD) {
                    const uint8_t subject = val[0];
                    iotdata_node_settings_rule_t rules[IOTDATA_NODE_SETTINGS_RULES_MAX];
                    uint8_t n = 0;
                    size_t at = IOTDATA_NODE_SETTINGS_REPORT_HEAD;
                    bool malformed = false;
                    while (at < (size_t)vlen) {
                        const uint8_t trigger = val[at];
                        if (trigger == IOTDATA_NODE_TRIGGER_NONE)
                            at += 1u;
                        else {
                            if (at + (size_t)IOTDATA_NODE_SETTINGS_RULE_SIZE > (size_t)vlen || n >= (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX) {
                                malformed = true; /* a truncated rule, or more than this build holds */
                                break;
                            }
                            rules[n].trigger = trigger;
                            rules[n].period_m = iotdata_node_settings_get_u16(val, at + 1u);
                            rules[n].scope = iotdata_node_settings_get_u16(val, at + 3u);
                            rules[n].specific = iotdata_node_settings_get_u16(val, at + 5u);
                            n++;
                            at += (size_t)IOTDATA_NODE_SETTINGS_RULE_SIZE;
                        }
                    }
                    if (malformed)
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, -1, subject, n, IOTDATA_NODE_BB_ND_INVALID);
                    else if (iotdata_node_settings_report_is_pinned(subject))
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, -1, subject, n, IOTDATA_NODE_BB_ND_PINNED);
                    if (!malformed && !iotdata_node_settings_report_is_pinned(subject)) {
                        /* ONE COMPARISON, in _report_same, so an idempotent write does not flush the store --
                        and the answer is needed HERE too, because `changed` is what decides the commit. */
                        iotdata_node_settings_report_t want = { .subject = subject };
                        for (uint8_t i = 0; i < n; i++)
                            want.rule[i] = rules[i];
                        if (!_iotdata_node_settings_report_same(s, &want) && iotdata_node_settings_rules_set(s, subject, rules, n)) {
                            changed = true;
                            IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_APPLY, -1, subject, n, IOTDATA_NODE_BB_ND_OK);
                        } else
                            IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_SAME, -1, subject, n, IOTDATA_NODE_BB_ND_OK);
                    }
                }
                break;
            }
            case IOTDATA_NODE_SETTINGS_FILTER: {
                /* N x [index][station:u16][action], and an EMPTY value clears the operator's half.
                   A record may carry ONE row or a GROUP of them -- Matt asked for both: *"just
                   individual or in group delete/add as needed"* -- so the only framing rule is that
                   the length divides by the entry size.
                 *
                 * THE SEMANTICS ARE PER ENTRY, NOT PER WRITE. This is what the index bought: a row
                   is addressed, so one can be changed, removed or re-pointed at a different station
                   without restating the rest of the policy. A whole-block assign could not express
                   "swap this row's station" distinguishably from "write both rows" (I.14). */
                if (vlen == 0u) {
                    /* THE OPERATOR'S HALF ONLY. The application's rows are not in this block at all,
                       so there is nothing here to clear them WITH -- which is the principle being
                       real rather than an omission: the upper half is never written from here. */
                    if (s->filter_count) {
                        s->filter_count = 0;
                        changed = true;
                        _iotdata_node_settings_touch_filter();
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_APPLY, -1, IOTDATA_NODE_SETTINGS_FILTER, 0, IOTDATA_NODE_BB_ND_OK);
                    } else
                        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_SAME, -1, IOTDATA_NODE_SETTINGS_FILTER, 0, IOTDATA_NODE_BB_ND_OK);
                } else if ((vlen % IOTDATA_NODE_SETTINGS_FILTER_ENTRY_SIZE) != 0u)
                    IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, -1, IOTDATA_NODE_SETTINGS_FILTER, vlen, IOTDATA_NODE_BB_ND_INVALID);
                else
                    for (uint8_t at = 0; at < vlen; at += (uint8_t)IOTDATA_NODE_SETTINGS_FILTER_ENTRY_SIZE) {
                        const uint8_t index = val[at];
                        const uint16_t station = iotdata_node_settings_get_u16(val, (size_t)at + 1u);
                        const uint8_t action = val[at + 3u];
                        if (index >= IOTDATA_NODE_SETTINGS_FILTER_INDEX_PROPRIETARY) {
                            /* IGNORED, NOT REFUSED -- the ignore-unknown rule, applied to a half this
                               side does not own. The report afterwards is what says it did not take. */
                            IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, index, IOTDATA_NODE_SETTINGS_FILTER, station, IOTDATA_NODE_BB_ND_INVALID);
                            continue;
                        }
                        if (action > IOTDATA_NODE_CONTROL_NODE_FILTERS_ALLOW) {
                            IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, index, IOTDATA_NODE_SETTINGS_FILTER, action, IOTDATA_NODE_BB_ND_INVALID);
                            continue;
                        }
                        if (action == IOTDATA_NODE_CONTROL_NODE_FILTERS_NONE) {
                            /* NONE CLEARS THE ROW, and the vocabulary already had the word: NONE has
                               always meant "no filter: remove any entry for it". So a per-entry
                               delete needed no new action, only an address to apply it to. */
                            if (_iotdata_node_settings_filter_drop(s, index)) {
                                changed = true;
                                _iotdata_node_settings_touch_filter();
                                IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_APPLY, index, IOTDATA_NODE_SETTINGS_FILTER, 0, IOTDATA_NODE_BB_ND_OK);
                            } else
                                IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_SAME, index, IOTDATA_NODE_SETTINGS_FILTER, 0, IOTDATA_NODE_BB_ND_OK);
                        } else if (!station || station > IOTDATA_STATION_MAX)
                            IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, index, IOTDATA_NODE_SETTINGS_FILTER, station, IOTDATA_NODE_BB_ND_INVALID);
                        else {
                            const int r = _iotdata_node_settings_filter_set(s, index, station, action);
                            if (r > 0) {
                                changed = true;
                                _iotdata_node_settings_touch_filter();
                                IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_APPLY, index, IOTDATA_NODE_SETTINGS_FILTER, station, IOTDATA_NODE_BB_ND_OK);
                            } else if (r == 0)
                                IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_SAME, index, IOTDATA_NODE_SETTINGS_FILTER, station, IOTDATA_NODE_BB_ND_OK);
                            else /* the operator's half is full, and this is a row it does not hold */
                                IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_REFUSED, index, IOTDATA_NODE_SETTINGS_FILTER, station, IOTDATA_NODE_BB_ND_NOSPACE);
                        }
                    }
                break;
            }
            default:
                break; /* unknown key, or TOTAL, which a node has no use for in a write: skipped */
            }
        }
    }
    return changed;
}

static inline bool iotdata_node_settings_persists(const iotdata_node_state_t *const state) {
    return _iotdata_node_settings_saver || state;
}

static inline bool iotdata_node_settings_commit(iotdata_node_settings_t *const s, iotdata_node_state_t *const state) {
    assert(s);
    /* WHETHER IT REACHED THE STORE, which is the half of persistence that §1.9's system item had to
       restart a node to see. An APPLY with no COMMIT after it is a value this node will forget. */
    const bool ok = _iotdata_node_settings_saver ? _iotdata_node_settings_saver(s) : (state && iotdata_node_state_flush(state));
    IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_COMMIT, -1, 0, 0, ok ? IOTDATA_NODE_BB_ND_OK : IOTDATA_NODE_BB_ND_NOTREADY);
    return ok;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE CONFIG-KEY VIEW: ONE KEY PER SUBJECT, whose value is that subject's WHOLE RULE LIST.
 *
 * It used to be three keys per subject -- `-at-startup`, `-period-m`, `-scope` -- on the stated
 * grounds that a flat text surface "cannot express a rule LIST". That was true and it was also the
 * end of the line, because this surface is not a convenience: ON THE GATEWAY IT IS HOW SETTINGS
 * PERSIST. A rule those three keys could not name was a rule the gateway forgot on restart, and
 * between them they could not name an ON_CHANGE rule, an ON_EVENT one, a `specific` at all, or a
 * second rule of the same trigger. The settings redesign made the rule the unit; this makes the key
 * the same unit, and then the file, the command line, the console and the wire all say one thing.
 *
 * THE GRAMMAR, which is also what a read prints, so a listing can be pasted back as a setting:
 *
 *     node-station             = 3867
 *     node-report-version     = at-startup
 *     node-report-status      = on-period:360m, on-change:1m/0x0001
 *     node-report-receive     = on-period:360m/5
 *     node-report-config      = on-change
 *     node-report-diagnostics = never
 *
 *     list ::= "never" | rule ("," rule)*
 *     rule ::= trigger [ ":" <n> "m" ] [ "/" scope [ "/" specific ] ]
 *
 * THE PERIOD CARRIES ITS UNIT IN THE VALUE, since the key now names a list rather than a field: the
 * `m` is REQUIRED and a bare number is refused. That keeps the discipline the three keys had in
 * their names -- a change of unit breaks the spelling instead of passing silently -- and it is why
 * `360` is an error rather than six hours or six minutes read with equal confidence.
 *
 * SCOPE AND SPECIFIC CARRY NO UNIT, and that is not an omission: the unit is the SUBJECT's --
 * seconds for RECEIVE's window, a group bitmask for STATUS, a selector for CONTENT -- so there is
 * no one unit to write. Hex is accepted and is how a mask should be written.
 *
 * ASSIGNED WHOLE, like every other way of writing a rule list. A key does not patch one field of
 * one rule: "open every two hours for five thousand seconds" must not be assemblable out of two
 * writes that were each sensible on their own. */
#define IOTDATA_NODE_SETTINGS_KEY_PREFIX    "node-"
#define IOTDATA_NODE_SETTINGS_SCALAR_COUNT  1 /* station -- named below */
#define IOTDATA_NODE_SETTINGS_KEY_SLOTS     1 /* per subject: its rule list, whole */
#define IOTDATA_NODE_SETTINGS_KEY_COUNT     (IOTDATA_NODE_SETTINGS_SCALAR_COUNT + IOTDATA_NODE_SETTINGS_KEY_SLOTS * IOTDATA_NODE_TLV_SYSTEM_COUNT)
#define IOTDATA_NODE_SETTINGS_KEY_MAX       64
/* A rule prints as at most "on-period:65535m/0xFFFF/0xFFFF" (30) plus ", "; RULES_MAX of those,
   plus the NUL. `never` and a bare trigger are shorter, so this is the bound. */
#define IOTDATA_NODE_SETTINGS_RULES_STR_MAX (IOTDATA_NODE_SETTINGS_RULES_MAX * 32 + 1)

static inline bool _iotdata_node_settings_cat(char *const out, const size_t size, size_t *const n, const char *add) {
    if (out && n && add) {
        for (; *add != '\0'; add++) {
            if (*n + 1u >= size)
                return false;
            out[(*n)++] = *add;
        }
        out[*n] = '\0';
        return true;
    }
    return false;
}

static inline bool _iotdata_node_settings_u2a(uint32_t v, char *const out, const size_t size) {
    if (out) {
        char rev[12];
        size_t n = 0;
        do {
            rev[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        } while (v != 0 && n < sizeof(rev));
        if (n + 1u > size)
            return false;
        for (size_t i = 0; i < n; i++)
            out[i] = rev[n - 1u - i];
        out[n] = '\0';
        return true;
    }
    return false;
}

static inline bool _iotdata_node_settings_a2u(const char *const t, uint32_t *const out) {
    if (t && out) {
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
    return false;
}

static inline bool _iotdata_node_settings_a2b(const char *const t, bool *const out) {
    if (t && out) {
        if (!strcmp(t, "on") || !strcmp(t, "true") || !strcmp(t, "yes") || !strcmp(t, "1"))
            *out = true;
        else if (!strcmp(t, "off") || !strcmp(t, "false") || !strcmp(t, "no") || !strcmp(t, "0"))
            *out = false;
        else
            return false;
        return true;
    }
    return false;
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
    static const char *const name[IOTDATA_NODE_SETTINGS_SCALAR_COUNT] = { "station" };
    return (i >= 0 && i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT) ? name[i] : NULL;
}

static inline uint8_t _iotdata_node_settings_key_subject(const int i) {
    return (uint8_t)((i - IOTDATA_NODE_SETTINGS_SCALAR_COUNT) / IOTDATA_NODE_SETTINGS_KEY_SLOTS);
}

static inline bool iotdata_node_settings_key_name(const int i, char *const out, const size_t size) {
    if (out && size > 0 && i >= 0 && i < IOTDATA_NODE_SETTINGS_KEY_COUNT) {
        out[0] = '\0';
        size_t n = 0;
        if (_iotdata_node_settings_cat(out, size, &n, IOTDATA_NODE_SETTINGS_KEY_PREFIX)) {
            if (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT)
                return _iotdata_node_settings_cat(out, size, &n, iotdata_node_settings_scalar_name(i));
            const uint8_t subject = _iotdata_node_settings_key_subject(i);
            const char *const name = iotdata_node_tlv_name(subject);
            if (name && iotdata_node_tlv_is_reportable(subject))
                return _iotdata_node_settings_cat(out, size, &n, "report-") && _iotdata_node_settings_cat(out, size, &n, name);
        }
    }
    return false;
}

static inline bool _iotdata_node_settings_same(const char *a, const char *b, const bool prefix) {
    if (a && b) {
        while (*a != '\0' && *b != '\0' && (((*a | 0x20) == (*b | 0x20)) || ((*a == '_' || *a == '-') && (*b == '_' || *b == '-'))))
            a++, b++;
        return prefix ? (*b == '\0') : (*a == '\0' && *b == '\0');
    }
    return false;
}

/* One of the four by its bare name, or -1. The same spelling rules the config keys get: case and
   the -/_ difference do not matter, so a console typing window_s finds window-s. */
static inline int iotdata_node_settings_scalar_index(const char *const name) {
    if (name)
        for (int i = 0; i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT; i++)
            if (_iotdata_node_settings_same(name, iotdata_node_settings_scalar_name(i), false))
                return i;
    return -1;
}

static inline int iotdata_node_settings_key_index(const char *const key) {
    if (key) {
        char name[IOTDATA_NODE_SETTINGS_KEY_MAX];
        for (int i = 0; i < IOTDATA_NODE_SETTINGS_KEY_COUNT; i++)
            if (iotdata_node_settings_key_name(i, name, sizeof(name)) && _iotdata_node_settings_same(key, name, false))
                return i;
    }
    return -1;
}

static inline bool iotdata_node_settings_key_is_ours(const char *const key) {
    return key && _iotdata_node_settings_same(key, IOTDATA_NODE_SETTINGS_KEY_PREFIX, true);
}

/* ONE RULE AS TEXT. Fields that say nothing are left out, so the common cases read as the short
   things they are -- `at-startup`, `on-change`, `on-period:360m` -- and only a rule that really
   narrows pays for the rest. A trailing 0 is never printed, which is what makes a read's output a
   legal input: parsing it back gives the same rule. */
static inline bool _iotdata_node_settings_rule_fmt(const iotdata_node_settings_rule_t *const r, char *const out, const size_t size, size_t *const n) {
    assert(r);
    char num[12];
    if (!_iotdata_node_settings_cat(out, size, n, iotdata_node_trigger_str(r->trigger)))
        return false;
    if (r->period_m)
        if (!_iotdata_node_settings_cat(out, size, n, ":") || !_iotdata_node_settings_u2a(r->period_m, num, sizeof(num)) || !_iotdata_node_settings_cat(out, size, n, num) || !_iotdata_node_settings_cat(out, size, n, "m"))
            return false;
    /* `specific` without `scope` still needs its separator, so a scope of 0 is printed when
       something after it is not -- the position is what names the field. */
    if (r->scope || r->specific)
        if (!_iotdata_node_settings_cat(out, size, n, "/") || !_iotdata_node_settings_u2a(r->scope, num, sizeof(num)) || !_iotdata_node_settings_cat(out, size, n, num))
            return false;
    if (r->specific)
        if (!_iotdata_node_settings_cat(out, size, n, "/") || !_iotdata_node_settings_u2a(r->specific, num, sizeof(num)) || !_iotdata_node_settings_cat(out, size, n, num))
            return false;
    return true;
}

/* A SUBJECT'S WHOLE LIST AS TEXT, and `never` when it has none -- which is a value and reads as
   one, as against an absent key, which says "leave this subject alone". */
static inline bool iotdata_node_settings_rules_fmt(const iotdata_node_settings_t *const s, const uint8_t subject, char *const out, const size_t size) {
    assert(s);
    if (out && size > 0) {
        out[0] = '\0';
        size_t n = 0;
        const uint8_t count = iotdata_node_settings_rule_count(s, subject);
        if (!count)
            return _iotdata_node_settings_cat(out, size, &n, "never");
        for (uint8_t i = 0; i < count; i++) {
            const iotdata_node_settings_rule_t *const r = iotdata_node_settings_rule_at(s, subject, i);
            if (!r)
                break; /* cannot happen below rule_count; -Wnull-dereference is right that nothing proves it */
            if (i > 0u && !_iotdata_node_settings_cat(out, size, &n, ", "))
                return false;
            if (!_iotdata_node_settings_rule_fmt(r, out, size, &n))
                return false;
        }
        return true;
    }
    return false;
}

/* A RECEIVED RULE LIST AS TEXT, read straight off the wire.
 *
 * For a reader holding somebody ELSE'S record rather than a settings block of its own -- the
 * gateway's MQTT door, which could WRITE a schedule and could not read one back, so the one subject
 * whose whole point is being read before it is written came out as raw hex.
 *
 * NOT iotdata_node_settings_apply() INTO A SCRATCH BLOCK, which is the obvious way and is a trap:
 * apply() calls _iotdata_node_settings_touch(), and the dirty mask it touches is a FILE-STATIC. So
 * decoding a neighbour's settings would mark OUR OWN as changed, and a node with an on-change rule
 * would then report a schedule nobody had altered.
 *
 * The walk is the wire's own, byte for byte as apply() reads it, and the output is rules_fmt()'s --
 * so `parse(format(x)) == x` still holds for a manager that reads a list back and writes it again.
 * Returns false on a truncated record rather than printing half a list. */
static inline bool iotdata_node_settings_record_fmt(const uint8_t *const val, const uint8_t vlen, uint8_t *const subject_out, char *const out, const size_t size) {
    if (val && out && size > 0 && vlen >= IOTDATA_NODE_SETTINGS_REPORT_HEAD) {
        out[0] = '\0';
        if (subject_out)
            *subject_out = val[0];
        size_t n = 0, at = IOTDATA_NODE_SETTINGS_REPORT_HEAD;
        uint8_t count = 0;
        while (at < (size_t)vlen)
            if (val[at] == IOTDATA_NODE_TRIGGER_NONE) {
                at += 1u; /* a hole the sender left: a byte, and nothing else */
            } else {
                if (at + (size_t)IOTDATA_NODE_SETTINGS_RULE_SIZE > (size_t)vlen)
                    return false;
                const iotdata_node_settings_rule_t r = {
                    .trigger = val[at],
                    .period_m = iotdata_node_settings_get_u16(val, at + 1u),
                    .scope = iotdata_node_settings_get_u16(val, at + 3u),
                    .specific = iotdata_node_settings_get_u16(val, at + 5u),
                };
                if (count > 0u && !_iotdata_node_settings_cat(out, size, &n, ", "))
                    return false;
                if (!_iotdata_node_settings_rule_fmt(&r, out, size, &n))
                    return false;
                count++;
                at += (size_t)IOTDATA_NODE_SETTINGS_RULE_SIZE;
            }
        if (!count)
            return _iotdata_node_settings_cat(out, size, &n, "never");
        return true;
    }
    return false;
}

/* TEXT TO A RULE LIST, whole or not at all. Returns false and leaves `*count` untouched on anything
   it cannot read: a half-applied list is the one outcome a settings write may not have. */
static inline bool iotdata_node_settings_rules_parse(const char *text, iotdata_node_settings_rule_t *const rules, uint8_t *const count) {
    if (text && rules && count) {
        while (*text == ' ' || *text == '\t')
            text++;
        if (*text == '\0')
            return false; /* an empty value is not "never": say never */
        if (_iotdata_node_settings_same(text, "never", false) || _iotdata_node_settings_same(text, "off", false) || _iotdata_node_settings_same(text, "none", false)) {
            *count = 0;
            return true;
        }
        uint8_t n = 0;
        while (*text != '\0') {
            char tok[40];
            size_t at = 0;
            while (*text != '\0' && *text != ',') {
                if (*text != ' ' && *text != '\t') {
                    if (at + 1u >= sizeof(tok))
                        return false; /* a token this long is a typo, not a rule */
                    tok[at++] = *text;
                }
                text++;
            }
            tok[at] = '\0';
            if (*text == ',')
                text++;
            if (at == 0u)
                return false; /* an empty element: "a,,b" is a typo and reads as one */
            if (n >= (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX)
                return false; /* more rules than this build holds: refused, not truncated */

            /* split on the separators IN PLACE, so each field is parsed by the one parser there is */
            char *period = NULL, *scope = NULL, *specific = NULL;
            for (size_t k = 0; k < at; k++)
                if (tok[k] == ':' && !period && !scope)
                    tok[k] = '\0', period = &tok[k + 1u];
                else if (tok[k] == '/') {
                    tok[k] = '\0';
                    if (!scope)
                        scope = &tok[k + 1u];
                    else if (!specific)
                        specific = &tok[k + 1u];
                    else
                        return false; /* a third slash: there is no fourth field */
                }

            iotdata_node_settings_rule_t r = { 0, 0, 0, 0 };
            r.trigger = iotdata_node_trigger_from_str(tok);
            if (r.trigger == IOTDATA_NODE_TRIGGER_NONE)
                return false;
            uint32_t v = 0;
            if (period) {
                /* THE UNIT IS REQUIRED. A bare number is refused rather than assumed to be minutes --
                the whole reason the unit is written at all is that an assumption here is silent. */
                const size_t pl = strlen(period);
                if (pl < 2u || (period[pl - 1u] | 0x20) != 'm')
                    return false;
                period[pl - 1u] = '\0';
                if (!_iotdata_node_settings_a2u(period, &v) || v > 0xFFFFu)
                    return false;
                r.period_m = (uint16_t)v;
            }
            if (scope) {
                if (!_iotdata_node_settings_a2u(scope, &v) || v > 0xFFFFu)
                    return false;
                r.scope = (uint16_t)v;
            }
            if (specific) {
                if (!_iotdata_node_settings_a2u(specific, &v) || v > 0xFFFFu)
                    return false;
                r.specific = (uint16_t)v;
            }
            rules[n++] = r;
        }
        *count = n;
        return true;
    }
    return false;
}

static inline bool iotdata_node_settings_key_read(const iotdata_node_settings_t *const s, const int i, char *const out, const size_t size) {
    assert(s);
    if (out && size > 0 && i >= 0 && i < IOTDATA_NODE_SETTINGS_KEY_COUNT)
        return i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT ? _iotdata_node_settings_u2a(s->station, out, size) : iotdata_node_settings_rules_fmt(s, _iotdata_node_settings_key_subject(i), out, size);
    return false;
}

/* A KEY ASSIGNS THE SUBJECT'S WHOLE LIST, which is the same contract the wire and the console have:
   a rule is one instruction and a list is one value. Validated whole and applied whole, so a
   refusal leaves the node exactly as it was. */
static inline bool iotdata_node_settings_key_write(iotdata_node_settings_t *const s, const int i, const char *const text) {
    assert(s);
    if (text && i >= 0 && i < IOTDATA_NODE_SETTINGS_KEY_COUNT) {
        if (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT) {
            uint32_t v = 0;
            if (!_iotdata_node_settings_a2u(text, &v) || v > 0xFFFFu || !iotdata_station_is_assignable((uint16_t)v))
                return false;
            if (s->station != (uint16_t)v)
                s->station = (uint16_t)v, _iotdata_node_settings_touch(31u);
            return true;
        }
        const uint8_t subject = _iotdata_node_settings_key_subject(i);
        if (iotdata_node_tlv_is_reportable(subject)) {
            iotdata_node_settings_rule_t rules[IOTDATA_NODE_SETTINGS_RULES_MAX];
            uint8_t n = 0;
            if (iotdata_node_settings_rules_parse(text, rules, &n))
                /* rules_set validates each rule against the SUBJECT (RECEIVE's window, the interval cap) and
                refuses the lot if one is wrong, so there is nothing to repeat here. */
                return iotdata_node_settings_rules_set(s, subject, rules, n);
        }
    }
    return false;
}

_Static_assert(IOTDATA_NODE_SETTINGS_PIN_STATION == (1u << 0), "the scalar pin bits must match the scalar key indices");
/* AND THERE IS A BIT PER SCALAR AND NO MORE. key_pin() below pins `1u << i` for a scalar key, so
   the bits ARE the scalar indices and a bit above the count is a protection with nothing behind it
   -- which is exactly what three of these had become. Adding a scalar means adding its bit here;
   this fails on the spot either way round. */
_Static_assert((~((1u << IOTDATA_NODE_SETTINGS_SCALAR_COUNT) - 1u) & (unsigned)IOTDATA_NODE_SETTINGS_PIN_STATION) == 0u, "every scalar pin bit must name a scalar key that exists");

static inline void iotdata_node_settings_key_pin(const int i) {
    if (i >= 0 && i < IOTDATA_NODE_SETTINGS_KEY_COUNT) {
        if (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT)
            iotdata_node_settings_pin((uint8_t)(1u << i)); /* STATION is the only scalar left */
        else
            iotdata_node_settings_pin_report(_iotdata_node_settings_key_subject(i));
        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_PIN, i, (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT) ? 0u : _iotdata_node_settings_key_subject(i), 0, IOTDATA_NODE_BB_ND_OK);
    } else
        /* A PIN OF A KEY THIS BUILD DOES NOT HAVE, which is a no-op today and reads from outside
           exactly like a pin that worked -- finding 30's shape, one layer up. */
        IOTDATA_NODE_DIAG_SETTINGS(IOTDATA_NODE_BB_NDS_PIN, i, 0, 0, IOTDATA_NODE_BB_ND_UNKNOWN);
}

static inline bool iotdata_node_settings_key_is_pinned(const int i) {
    if (i >= 0 && i < IOTDATA_NODE_SETTINGS_KEY_COUNT)
        return (i < IOTDATA_NODE_SETTINGS_SCALAR_COUNT) ? iotdata_node_settings_is_pinned((uint8_t)(1u << i)) : iotdata_node_settings_report_is_pinned(_iotdata_node_settings_key_subject(i));
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_SETTINGS_H */
