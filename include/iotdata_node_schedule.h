#ifndef IOTDATA_NODE_SCHEDULE_H
#define IOTDATA_NODE_SCHEDULE_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_schedule.h - WHEN a node speaks unasked.
//
// LIFTED OUT OF iotdata_node_runtime.h UNCHANGED (2026-11-26). Every function below is the one that
// was there, in the order it was in; nothing was rewritten in the move, so a diff of this file
// against that one's history is a diff of positions only.
//
// WHY ITS OWN FILE. The scheduler is COUPLED to the runtime but it is not PART of it. The runtime
// answers questions -- it holds iotdata_node_t, dispatches a request to a builder, and sends what
// comes back -- and it can do every bit of that with no scheduler and no settings at all: an
// ASKED-only node is a complete node. This is the OFFERED half, and it is the half an application
// might legitimately not want.
//
// WHAT STAYED BEHIND, AND WHY THE SEAM IS NOT CLEAN YET. The scheduler's STATE still lives in
// iotdata_node_t -- the sched_* fields -- so this file reads and writes another file's struct, and
// the include order is therefore load-bearing: this header must come AFTER iotdata_node_runtime.h,
// because it needs the whole struct and not a forward declaration. Making the separation real means
// those fields becoming a sub-struct this file owns, which is a CHANGE and not a move, so it is not
// in this step.
//
// AND TWO FIELDS IN THAT STRUCT ARE NOT OURS DESPITE THE NAME: `sched_build` and `sched_ctx` are the
// BUILD TABLE seam -- set by iotdata_node_build_attach(), read by the runtime's own dispatch. They
// carry the sched_ prefix because they arrived alongside the scheduler, not because the scheduler
// owns them; it never touches either. iotdata_node_build_attach() accordingly stayed behind.
//
// WHAT ELSE STAYED: _iotdata_node_persist_status(), which three STATUS builders use and which is a
// state question rather than a scheduling one. iotdata_node_status_persist_tick() came HERE, because
// it is a NOTIFIER -- its whole job is to turn a threshold crossing into schedule_changed() -- and
// the notifier family belongs together.
//
// THE CONTEXT POINTER IS ASSERTED, NOT GUARDED, as everywhere in this tree -- see THE CONTEXT
// POINTER IS NOT OPTIONAL in iotdata_node_runtime.h, whose struct these functions take.
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <assert.h>

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SCHEDULER -- the OFFERED half of the node protocol, in one place
//
// WHAT IT IS FOR. Every node emits reports nobody asked for: an identity at boot, a heartbeat on a
// period, a notification when something changed. Until now each application carried its own loop for
// that -- four applications and two node modules, each walking the reportable types itself, two of
// them with a comment explaining that the cadence must not differ by accident, which is the comment a
// duplicated rule grows. This is that loop, once.
//
// SIBLINGS, NOT A HIERARCHY. The scheduler drives AT_STARTUP and ON_PERIOD, because it holds the
// clock and the rules. The MODULES drive ON_CHANGE and ON_EVENT, because they are the only ones who
// know something happened at all. And the state splits the same way:
//
//   the MODULE stores WHAT changed      a dirty flag per item, at whatever granularity it chooses.
//                                       Module-shaped, module-sized, and only it can size it.
//   the SCHEDULER stores WHEN to emit   per rule, a stamp and a pending bit. Uniform, bounded by
//                                       the rule table, and nothing to do with meaning.
//
// DIRTY FLAGS ARE WHAT MAKE COALESCING WORK, and that is the argument for the split rather than a
// consequence of it. Three config rows changing inside a one-minute floor must give ONE report
// naming three rows -- not three reports, and not one naming only the last change. Flags accumulate
// for free and the subject's BUILDER packs whatever is set when this fires. Module storage gives
// coalescing; the stamp here gives rate limiting; neither does both.
//
// SO NOTHING READS ACROSS THE BOUNDARY. This code never looks at a dirty flag and a module never
// looks at the clock. Its whole job on firing is: call the builder, and if the frame went, stamp the
// rule and clear its pending bit.
//
// IT KNOWS NUMBERS, NOT MEANINGS. A rule's `specific` is compared and never interpreted. The one
// case that cannot be is a `specific` that is a THRESHOLD or a LEVEL, and the answer is that the
// MODULE compares it -- it can read its own rule through iotdata_node_settings_rule_at() -- and
// reports a plain bit. The comparison that needs meaning happens where the meaning is.
//
// ONE EMISSION PER TICK. If three rules fall due together the other two wait for the next tick,
// which is the same doctrine iotdata_node_report_paged states for paging: at 2.4kbps against a
// 180ms inter-frame floor, a loop in here is a node colliding with itself. The application's own
// cadence is the spacing, and this inherits it rather than owning a delay. It is also how the
// startup burst keeps the gap the applications used to put between its frames by hand.
//
// AND A REFUSED FRAME CONSUMES NOTHING, which this file already says about the sequence number: a
// failed transmit leaves the stamp alone and the pending bit set, or a dropped frame silently
// becomes a skipped report.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* HOW MANY CONSECUTIVE REFUSALS A RULE IS WORTH. A frame the radio would not take is worth
   retrying, because a radio that has not finished starting refuses the first attempt and an
   identity nobody ever hears is worse than a late one. A subject this node cannot BUILD is worth
   retrying exactly as often, because the two are indistinguishable from here -- and then it has to
   stop, or an unbuildable rule asks its builder on every pass of the application's loop for ever.
   Today every node has one: the default settings give RECEIVE a period and nothing anywhere builds
   a RECEIVE report, because a window is advertised inside an outbound frame rather than reported. */
#ifndef IOTDATA_NODE_SCHEDULE_TRIES
#define IOTDATA_NODE_SCHEDULE_TRIES 8
#endif

/* AND HOW FAR APART THEY ARE WORTH COUNTING (2026-12-15). The budget above is only a budget if a
   try costs something, and an ATTEMPT IS FREE: it is one call to a builder that returns false. So
   the count alone measures the application's loop rate, not the radio's patience -- and on the
   relay, whose app_exec() has no delay in it whatever, eight tries were spent in about eight
   milliseconds while a 171-byte frame needs ~570ms of air at 2.4kbps plus the 180ms inter-frame
   floor. A rule was therefore abandoned for a radio that was simply busy sending the frame the rule
   before it had queued, which is reproducible in a long run and invisible on an idle bench.
   One frame's worth of air is the natural unit, so a try is charged at most once per interval and
   the eight become eight SECONDS of a radio that will not take a frame. The attempt itself is still
   made on every pass -- it is free, that is the whole point -- so a rule still goes the instant the
   radio frees rather than waiting out the rest of its interval. */
#ifndef IOTDATA_NODE_SCHEDULE_TRY_INTERVAL_MS
#define IOTDATA_NODE_SCHEDULE_TRY_INTERVAL_MS 1000u
#endif

/* THE CONTINUOUS CLOCK, derived from whatever the caller's platform clock says. Mutating on
   purpose: every entry point passes its now_ms through here first, and a second call in the same
   pass adds nothing, so the conversion costs one subtraction wherever it happens. */
static inline uint32_t _iotdata_node_sched_now(iotdata_node_t *const n, const uint32_t now_ms) {
    assert(n);
    if (!n->sched_clock_begun) {
        n->sched_clock_begun = true;
        n->sched_seen_ms = now_ms;
    } else {
        const uint32_t d = now_ms - n->sched_seen_ms; /* unsigned, so a 49-day wrap is still a span */
        n->sched_seen_ms = now_ms;
        if (d <= 0x7FFFFFFFu)
            n->sched_clock_ms += d;
        /* else: backwards. The platform clock restarted under us -- which on an ESP32 is what a deep
        sleep does to esp_timer -- and the sleep itself was added before we went down. */
    }
    return n->sched_clock_ms;
}

/* THE CONTINUOUS CLOCK, READ AND NOT ADVANCED -- the one clock on this node that means the same
 * thing before and after a sleep. Everything above derives it as a side effect of being ticked;
 * this is for a reader that needs the value and must not move it.
 *
 * WHY ANYTHING OUTSIDE THE SCHEDULE WANTS IT: a stamp taken on hw_time_ms() cannot be compared
 * across a wake, because esp_timer restarts at zero -- so any span that outlives a sleep cycle
 * (an offer's age, a transfer's hour-scale deadline) has to be measured on this instead. See the
 * long note above and THE AGE OF A STORED OFFER in iotdata_node_content_manifest.h.
 *
 * IT IS RTC-HELD, NOT PERSISTED. A deep sleep keeps it; pulling the power does not. A reader that
 * stores stamps must therefore cope with its own stamps appearing to be in the FUTURE after a cold
 * boot, which is the signal that this clock restarted underneath them. */
static inline uint32_t iotdata_node_schedule_clock_ms(const iotdata_node_t *const n) {
    assert(n);
    return n->sched_clock_ms;
}

/* A SPAN THE PLATFORM CLOCK WILL NOT SHOW: a deep sleep, told to the schedule before it happens,
   exactly as iotdata_node_window_advance() is told the same cycle. An always-on node never calls
   this and its clock is simply the platform's, offset. */
static inline void iotdata_node_schedule_elapsed(iotdata_node_t *const n, const uint32_t ms) {
    assert(n);
    n->sched_clock_ms += ms;
}

/* WHOSE RULES. The attached set if there is one, else the node's own through its params -- live, not
   latched at begin(), so a settings block that is restored from flash after the node is built is
   still the one the schedule walks. */
static inline const iotdata_node_settings_t *_iotdata_node_sched_settings(const iotdata_node_t *const n) {
    assert(n);
    return n->sched_settings ? n->sched_settings : (n->cfg ? n->cfg->settings : NULL);
}

/* THE DIAGNOSTICS SEAM -- no-opped here, defined by iotdata_node_diagnostics_node.h when an app
   includes that BEFORE this header. See it for why this is a macro and not a function pointer. */
#ifndef IOTDATA_NODE_DIAG_SCHEDULE
#define IOTDATA_NODE_DIAG_SCHEDULE(...) ((void)0)
#define _IOTDATA_NODE_DIAG_DEFAULTED    1
#endif

/* WHOSE EMITTER. See iotdata_node_schedule_report_fn.
 *
 * AND THE ONE PLACE EVERY UNPROMPTED REPORT PASSES THROUGH, which is why the record is here and
 * not at the call site: a report that fires is the one event in the node with no asker to name it,
 * so without this the log shows a transmission and nothing about WHY. The trigger is the answer
 * and it is the caller's to supply -- see _iotdata_node_sched_fire. */
static inline bool _iotdata_node_sched_emit_rule(iotdata_node_t *const n, const uint8_t subject, const uint8_t *const sel, const uint8_t sellen, const uint32_t now_ms, __attribute__((unused)) const uint8_t trigger) {
    assert(n);
    const bool ok = n->sched_report ? n->sched_report(n->sched_ctx, subject, sel, sellen, now_ms) : iotdata_node_report_select(n, subject, sel, sellen);
    IOTDATA_NODE_DIAG_SCHEDULE(subject, trigger, sellen, ok ? IOTDATA_NODE_BB_ND_OK : IOTDATA_NODE_BB_ND_NOTREADY);
    return ok;
}

static inline bool _iotdata_node_sched_emit(iotdata_node_t *const n, const uint8_t subject, const uint8_t *const sel, const uint8_t sellen, const uint32_t now_ms) {
    return _iotdata_node_sched_emit_rule(n, subject, sel, sellen, now_ms, 0u);
}

/* Say whose rules and whose emitter, for a node layer that is not this header's. Call it before
   iotdata_node_schedule_begin(); an end device calls it never. */
static inline void iotdata_node_schedule_attach(iotdata_node_t *const n, const iotdata_node_settings_t *const settings, const iotdata_node_schedule_report_fn report, void *const ctx) {
    assert(n);
    n->sched_settings = settings;
    n->sched_report = report;
    n->sched_ctx = ctx;
}

static inline uint8_t _iotdata_node_sched_slot(const uint8_t ri, const uint8_t j) {
    return (uint8_t)(ri * (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX + j);
}
static inline bool _iotdata_node_sched_pending(const iotdata_node_t *const n, const uint8_t slot) {
    assert(n);
    return ((n->sched_pending[slot / 32u] >> (slot % 32u)) & 1u) != 0;
}
static inline void _iotdata_node_sched_pend(iotdata_node_t *const n, const uint8_t slot, const bool on) {
    assert(n);
    n->sched_pending[slot / 32u] = on ? n->sched_pending[slot / 32u] | (uint32_t)1u << (slot % 32u) : n->sched_pending[slot / 32u] & ~((uint32_t)1u << (slot % 32u));
}
static inline bool _iotdata_node_sched_stamped(const iotdata_node_t *const n, const uint8_t slot) {
    assert(n);
    return ((n->sched_stamped[slot / 32u] >> (slot % 32u)) & 1u) != 0;
}

/* WHEN THIS RULE IS NEXT DUE, as a delay from now. 0 means now; UINT32_MAX means never, which is a
   real answer -- a rule with no pending notification is not waiting for anything. */
static inline uint32_t _iotdata_node_sched_due_in(const iotdata_node_t *const n, const uint8_t ri, const uint8_t j, const iotdata_node_settings_rule_t *const r, const uint32_t now_ms) {
    assert(n);
    if (r) {
        const uint8_t slot = _iotdata_node_sched_slot(ri, j);
        const uint32_t since = now_ms - n->sched_last_ms[ri][j]; /* unsigned, so a tick wrap is still a span */
        switch (r->trigger) {
        case IOTDATA_NODE_TRIGGER_AT_STARTUP:
            if (_iotdata_node_sched_pending(n, slot)) {
                const uint32_t waited = now_ms - n->sched_begin_ms;
                return (waited >= n->sched_jitter_ms) ? 0u : (n->sched_jitter_ms - waited);
            }
            break;
        case IOTDATA_NODE_TRIGGER_ON_PERIOD:
            if (r->period_m) {
                /* THE FIRST ONE CARRIES THE PHASE, and every one after it inherits it for free, because a
                firing stamps the instant it actually went. */
                const uint32_t every = (uint32_t)r->period_m * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS + (_iotdata_node_sched_stamped(n, slot) ? 0u : n->sched_jitter_ms);
                return (since >= every) ? 0u : (every - since);
            }
            break;
        case IOTDATA_NODE_TRIGGER_ON_CHANGE:
        case IOTDATA_NODE_TRIGGER_ON_EVENT:
            if (_iotdata_node_sched_pending(n, slot)) {
                if (_iotdata_node_sched_stamped(n, slot)) {
                    const uint32_t floor_ms = (uint32_t)r->period_m * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS;
                    return (since >= floor_ms) ? 0u : (floor_ms - since);
                }
                return 0u; /* never emitted, so there is no floor to serve */
            }
            break;
        default:
            break;
        }
    }
    return UINT32_MAX;
}

/* A RULE THAT IS A SPECIFICATION AND NOT A SCHEDULE -- the scheduler half of H1 (2026-11-26), and
 * the half whose absence kept H1 open for a generation.
 *
 * RECEIVE's rule IS THE WINDOW: iotdata_node_settings.h says it in those words, and
 * iotdata_node_settings_window_s() and _interval_s() read the record back as CONFIG. Nothing is
 * meant to be EMITTED when it comes due. Wire a builder without this and the window spec becomes a
 * six-hourly report that takes the one frame per tick STATUS wanted -- which is exactly what
 * happened, and what iotdata_node_runtime.h's builder note records.
 *
 * So the rule is skipped HERE, at both loops that walk the table, rather than refused downstream:
 * a refusal is retried eight times before the give-up budget retires it, on every boot, which is
 * what the old hole actually cost. A REQUEST for RECEIVE is answered like any other subject's.
 *
 * ONE SUBJECT TODAY, and a predicate rather than a comparison because the question is "is this
 * subject's rule a specification" and a second one would otherwise be a second place to look. */
static inline bool _iotdata_node_sched_is_specification(const uint8_t subject) {
    return subject == IOTDATA_NODE_TLV_RECEIVE;
}

/* The ONE deadline, recomputed after anything that could move it. This is what makes a tick a single
   comparison instead of a walk of every rule on every pass -- which is nothing on an ESP32 and
   measurable on the AVR target this library still builds for. */
static inline void _iotdata_node_sched_rearm(iotdata_node_t *const n, const uint32_t now_ms) {
    assert(n);
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    uint32_t soonest = UINT32_MAX;
    if (set)
        for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++)
            if (!_iotdata_node_sched_is_specification(set->report[ri].subject))
                for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX && set->report[ri].rule[j].trigger != IOTDATA_NODE_TRIGGER_NONE; j++) {
                    const iotdata_node_settings_rule_t *const r = &set->report[ri].rule[j];
                    const uint32_t in = _iotdata_node_sched_due_in(n, ri, j, r, now_ms);
                    if (in < soonest)
                        soonest = in;
                }
    n->sched_idle = (soonest == UINT32_MAX);
    n->sched_next_ms = n->sched_idle ? now_ms : (now_ms + soonest);
}

/* Arm the schedule. AT_STARTUP rules become OWED here and stay owed until a frame actually goes --
   the applications did this with a bitmap and a retry count, and the retry mattered: a radio that
   has not finished starting refuses the first attempt, and an identity nobody ever hears is worse
   than a late one.
 *
 * AND EVERY NODE TAKES ITS OWN PLACE IN THE WINDOW. A fleet that lost power together comes back
 * together, so a fixed settle delay would have them all announce in the same second 30 seconds
 * later rather than in the same second immediately -- which is not a fix, it is the same collision
 * moved. STARTUP_BACKOFF_MS is therefore a WINDOW and this is an offset into it, which is what
 * relay_node.h has always done with it by hand. The offset applies to the PERIODIC rules too, as a
 * phase: stamping them all from a common `now` spreads the burst and then re-collides the fleet on
 * every period for ever after. A rule's first period lands a phase late and keeps that phase,
 * because each firing stamps the instant it actually went.
 *
 * `entropy` is the application's -- a MAC word, an esp_random(), whatever it has. The station is
 * mixed in so that a caller with none still spreads a fleet, since adjacent station ids must not
 * give adjacent offsets. */
/* WHERE A STATION SITS in the startup window. Pure, so a caller can ask before it begins and a test
   can ask without a clock. The station is MIXED rather than used: adjacent station ids must not give
   adjacent offsets, or a bench of three consecutive nodes is spread by three milliseconds. */
static inline uint32_t iotdata_node_schedule_offset_ms(const uint16_t station, const uint32_t entropy) {
    const uint32_t window = (uint32_t)IOTDATA_NODE_SETTINGS_DEFAULT_STARTUP_BACKOFF_MS;
    return window ? ((entropy ^ ((uint32_t)station * 2654435761u)) % window) : 0u;
}

static inline void iotdata_node_schedule_begin(iotdata_node_t *const n, const uint32_t platform_now_ms, const uint32_t entropy) {
    assert(n);
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    n->sched_begin_ms = now_ms;
    n->sched_begun = true;
    n->sched_jitter_ms = iotdata_node_schedule_offset_ms(n->station, entropy);
    for (size_t i = 0; i < sizeof(n->sched_pending) / sizeof(n->sched_pending[0]); i++)
        n->sched_pending[i] = n->sched_stamped[i] = 0u;
    if (set)
        for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++)
            for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; j++) {
                n->sched_last_ms[ri][j] = now_ms;
                n->sched_try_ms[ri][j] = now_ms;
                n->sched_tries[ri][j] = 0;
                if (set->report[ri].rule[j].trigger == IOTDATA_NODE_TRIGGER_AT_STARTUP)
                    _iotdata_node_sched_pend(n, _iotdata_node_sched_slot(ri, j), true);
            }
    _iotdata_node_sched_rearm(n, now_ms);
}

/* WOULD A TICK DO ANYTHING? Asked by a SLEEPY node before it powers a radio, which is the one
   caller for whom the answer is worth more than the tick: an always-on node simply ticks and gets
   false. Advances the clock, like every other entry point, so asking is never free but is never
   more than a subtraction either. */
static inline bool iotdata_node_schedule_due(iotdata_node_t *const n, const uint32_t platform_now_ms) {
    assert(n);
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    if (_iotdata_node_sched_settings(n) && n->sched_begun && !n->sched_idle)
        return (uint32_t)(now_ms - n->sched_next_ms) <= 0x7FFFFFFFu;
    return false;
}

/* WHERE THIS NODE SITS in the startup window, for a test that must know and a console that wants to
   say why nothing has gone out yet. */
static inline uint32_t iotdata_node_schedule_jitter_ms(const iotdata_node_t *const n) {
    assert(n);
    return n->sched_jitter_ms;
}

/* WOULD ANY RULE USE A CLASSIFICATION? Asked by a module before it pays to derive one -- which on a
   sleepy node can mean reading a filename off flash. A module that does not care simply notifies
   with 0, which matches every rule. */
static inline bool iotdata_node_schedule_wants(const iotdata_node_t *const n, const uint8_t subject, const uint8_t trigger) {
    assert(n);
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    if (set)
        return iotdata_node_settings_rule_of(set, subject, trigger) != NULL;
    return false;
}

/* A WRITE REASSIGNED THESE SUBJECTS' RULES, so their timing starts again.
 *
 * WHY THIS IS NECESSARY AND NOT HYGIENE: the timing state is a parallel array indexed by a
 * subject's POSITION in the report table, because that is what keeps the persisted image pure
 * policy. A write replaces the rules at those positions -- so without this, a brand-new rule
 * inherits the stamp, the pending bit and the spent retry budget of whatever rule used to sit
 * there. It was seen on a bench: a STATUS period written down from six hours to two fired
 * immediately, because the slot still held a stamp from boot and "more than two minutes have
 * passed" was true of a rule that did not exist when that stamp was taken. Worse is available --
 * an added ON_CHANGE rule inheriting a pending bit fires for an event that happened to a different
 * rule.
 *
 * STAMPED FROM NOW AND NOT PENDING, which is what "new instruction" means: a period runs from the
 * write (with this node's phase, as at boot), a floor has nothing to serve yet, and an AT_STARTUP
 * rule added long after the node came up does NOT fire -- the node did not just start.
 *
 * `mask` is iotdata_node_settings_dirty_take()'s: bit N is subject N. The station's bit is ignored
 * here, since a station id is not a schedule. */
static inline void iotdata_node_schedule_rules_changed(iotdata_node_t *const n, const uint32_t mask, const uint32_t platform_now_ms) {
    assert(n);
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    if (set && mask) {
        for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++)
            if (set->report[ri].subject < 31u && ((mask >> set->report[ri].subject) & 1u))
                for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; j++) {
                    const uint8_t slot = _iotdata_node_sched_slot(ri, j);
                    n->sched_last_ms[ri][j] = now_ms;
                    n->sched_try_ms[ri][j] = now_ms;
                    n->sched_tries[ri][j] = 0;
                    n->sched_stamped[slot / 32u] &= ~((uint32_t)1u << (slot % 32u));
                    _iotdata_node_sched_pend(n, slot, false);
                }
        _iotdata_node_sched_rearm(n, now_ms);
    }
}

/* THE MODULE'S ONE CALL. `specific` is what the occurrence was, as a number this layer never
   interprets: 0 in a RULE means "any", so a module with nothing to classify passes 0 and matches.
   Takes the PASS's clock and must not read one of its own -- every `now - then` here is an unsigned
   subtraction, and two milliseconds of the wrong sign is 4.29 billion the right one. */
static inline void _iotdata_node_sched_notify(iotdata_node_t *const n, const uint8_t subject, const uint16_t specific, const uint32_t platform_now_ms, const uint8_t trigger) {
    assert(n);
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    if (set) {
        const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
        for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++)
            if (set->report[ri].subject == subject) {
                for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX && set->report[ri].rule[j].trigger != IOTDATA_NODE_TRIGGER_NONE; j++) {
                    const iotdata_node_settings_rule_t *const r = &set->report[ri].rule[j];
                    /* THE WHOLE MATCH, and it knows nothing: 0 is any, otherwise the bits have to overlap */
                    if (r->trigger == trigger && (!r->specific || (r->specific & specific)))
                        _iotdata_node_sched_pend(n, _iotdata_node_sched_slot(ri, j), true);
                }
                break;
            }
        _iotdata_node_sched_rearm(n, now_ms);
    }
}

static inline void iotdata_node_schedule_changed(iotdata_node_t *const n, const uint8_t subject, const uint16_t specific, const uint32_t now_ms) {
    assert(n);
    _iotdata_node_sched_notify(n, subject, specific, now_ms, IOTDATA_NODE_TRIGGER_ON_CHANGE);
}

static inline void iotdata_node_schedule_event(iotdata_node_t *const n, const uint8_t subject, const uint16_t specific, const uint32_t now_ms) {
    assert(n);
    _iotdata_node_sched_notify(n, subject, specific, now_ms, IOTDATA_NODE_TRIGGER_ON_EVENT);
}

/* THE ONE STATUS FACT THAT IS A THRESHOLD, sampled once a pass and notified only when it MOVES.
 *
 * WHY A SAMPLE AND NOT A CALLBACK: the fact is derived -- it is a comparison between what the state
 * layer holds and what the store will take -- so there is no moment anybody could call us at. It is
 * four possible values and the comparison is two loads, which is cheaper than any mechanism that
 * would avoid it.
 *
 * THE FIRST SAMPLE IS NOT A CHANGE. A node that comes up unable to persist has not just become
 * unable to; the startup report says so if a rule asked for one, and a boot is not an event.
 *
 * CALLED BY EVERY NODE LAYER'S TICK, and it takes the store rather than reading n->cfg->state,
 * because the gateway and the relay keep theirs in their own struct and do not attach params at
 * all. Takes the PASS's clock, like every other notifier. */
static inline void iotdata_node_status_persist_tick(iotdata_node_t *const n, const iotdata_node_state_t *const state, const uint32_t now_ms) {
    assert(n);
    uint8_t now = 0;
    if (_iotdata_node_persist_status(state, &now)) {
        if (!n->status_persist_known) {
            n->status_persist_known = true;
            n->status_persist_last = now;
        } else if (now != n->status_persist_last) {
            n->status_persist_last = now;
            /* SCOPED TO THE GROUP THE FACT LIVES IN, so the report that follows is the node's scalars and
            not every table it keeps -- which on a gateway is a great deal of frame for one byte that
            moved. The rule's own scope wins when it fires; this is what the notification is ABOUT. */
            iotdata_node_schedule_changed(n, IOTDATA_NODE_TLV_STATUS, (uint16_t)IOTDATA_NODE_STATUS_SPECIFIC_PERSIST, now_ms);
        }
    }
}

/* HOW A RULE'S `scope` BECOMES A SELECTION -- the per-subject answer this file said was owed, and
 * the last thing standing between a rule and a narrowed report (2026-11-26).
 *
 * THE RULE FIELD THAT PROJECTS IS `scope`, AND `specific` IS NOT PROJECTED AT ALL. They are not two
 * candidates for one job: `scope` is "which PART of the subject this emission covers", which is
 * what a selection says, while `specific` is the ON_CHANGE / ON_EVENT MATCH -- the bits a notifying
 * module passes, compared in _iotdata_node_sched_notify() and never interpreted. Projecting
 * `specific` would give one field two meanings that DEPEND ON THE TRIGGER: on a startup rule it
 * would name keys, on a change rule it would name occurrences, and STATUS's seeded rule carries
 * SPECIFIC_PERSIST in it today. So a rule narrows by `scope`, and `specific` goes on saying when.
 *
 * AND IT IS PER SUBJECT BECAUSE THE VOCABULARIES ARE (TABLE 2 in iotdata_node.h). Three kinds:
 *
 *   A KEY WINDOW    VERSION, SETTINGS -- [base:u8][mask:u8], bit N of the low byte being key
 *                   `base + N`, expanded into the key LIST their builders read. A WINDOW is what a
 *                   rule can hold and a LIST is what the wire carries; the two are the same
 *                   statement in the two shapes available to them. A bare mask was the first
 *                   answer and reached keys 0..15 only, which is no key of CONFIG and none of
 *                   STATUS's mesh range -- see iotdata_node_select_from_key_window().
 *   A SCOPE BYTE    STATUS's groups, CONFIG's ALL/WRITTEN, CONTENT's manifests-or-items, VARIANT's
 *                   WANT mask. Exactly as before this function existed.
 *   NOTHING         RECEIVE, whose `scope` is a window LENGTH IN SECONDS and not a selector at all
 *                   -- E3's finding: a 300-second window truncates to 44 and would be read as one.
 *                   RECEIVE's producer reads it from iotdata_node_settings_window_s(), where the
 *                   name carries the unit. (RECEIVE has no builder either, which is H1.)
 *
 * A SCOPE WIDER THAN THE BYTE ITS SUBJECT READS SENDS NOTHING, rather than the low eight bits: the
 * truncation of 0x0100 is 0, which means "all of it" and would be an accident that reads as an
 * answer. The unqualified report is a SUPERSET of what was asked for, which is the honest failure.
 */
static inline uint8_t _iotdata_node_sched_select(const uint8_t subject, const uint16_t scope, uint8_t *const out, const uint8_t outmax) {
    switch (subject) {
    case IOTDATA_NODE_TLV_RECEIVE:
        return 0u;
    case IOTDATA_NODE_TLV_VERSION:
    case IOTDATA_NODE_TLV_VARIANT:
    case IOTDATA_NODE_TLV_REQUEST:
    case IOTDATA_NODE_TLV_CONTROL:
    case IOTDATA_NODE_TLV_SETTINGS:
        return iotdata_node_select_from_key_window(scope, out, outmax);
    default:
        if (scope == 0u || scope > 0xFFu || outmax == 0u)
            return 0u;
        out[0] = (uint8_t)scope;
        return 1u;
    }
}

/* ONE DUE REPORT, OR NONE. Returns true if a frame went. Call it every pass: the common case is one
   unsigned comparison and a return. */
static inline bool iotdata_node_schedule_tick(iotdata_node_t *const n, const uint32_t platform_now_ms) {
    assert(n);
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    /* CONVERTED EVEN WHEN THERE IS NOTHING TO DO, so the clock keeps up with the platform's on a
       node whose schedule is empty and then is not -- a rule written over the air must not find a
       clock that stopped advancing an hour ago. */
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    if (set && n->sched_begun && !n->sched_idle) {
        if ((uint32_t)(now_ms - n->sched_next_ms) <= 0x7FFFFFFFu) { /* not yet. An unsigned compare that survives the tick wrap. */
            bool sent = false;
            for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX && !sent; ri++)
                if (!_iotdata_node_sched_is_specification(set->report[ri].subject)) /* a window spec is not a report request: see the predicate */
                    for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX && set->report[ri].rule[j].trigger != IOTDATA_NODE_TRIGGER_NONE; j++) {
                        const iotdata_node_settings_rule_t *const r = &set->report[ri].rule[j];
                        if (!_iotdata_node_sched_due_in(n, ri, j, r, now_ms)) {
                            const uint8_t slot = _iotdata_node_sched_slot(ri, j);
                            /* THE BUILDER DOES THE REST, and it is the subject's own -- this layer projects the
                            rule onto a selection and asks. `specific` is NOT projected: see the projection. */
                            uint8_t sel[IOTDATA_NODE_SELECT_KEYS_MAX];
                            const uint8_t sellen = _iotdata_node_sched_select(set->report[ri].subject, r->scope, sel, (uint8_t)sizeof(sel));
                            if (_iotdata_node_sched_emit_rule(n, set->report[ri].subject, sellen ? sel : NULL, sellen, now_ms, r->trigger)) {
                                n->sched_last_ms[ri][j] = now_ms;
                                n->sched_stamped[slot / 32u] |= (uint32_t)1u << (slot % 32u);
                                n->sched_tries[ri][j] = 0;
                                n->sched_try_ms[ri][j] = now_ms; /* so the next cycle's first refusal is free, as this one's was */
                                _iotdata_node_sched_pend(n, slot, false);
                                sent = true;
                                break;
                            }
                            /* REFUSED, so the stamp and the pending bit are both left alone and this is still owed.
                             *
                             * THE GIVE-UP. A refusal is cheap to retry and ruinous to retry for ever, and the two
                             * reasons for one cannot be told apart from here: a radio that would not take the frame
                             * is transient, a subject with no builder never will be. So a rule gets a fixed budget
                             * of consecutive refusals and then its stamp is spent -- which is a NEXT PERIOD for a
                             * periodic rule and an abandonment for a startup one, each of which is the right answer
                             * for its trigger without this code having to know which it is looking at.
                             *
                             * AND IT IS SPENT IN TIME, NOT IN PASSES (2026-12-15). A try is charged at most once
                             * per TRY_INTERVAL_MS, so the budget is eight seconds of a busy radio rather than
                             * eight passes of whatever loop happens to be calling this. The attempt above is made
                             * every pass regardless, because an attempt is free and a rule should go the moment
                             * the radio frees; what is rationed is the CONCLUSION drawn from a refusal, which is
                             * the only part that was ever expensive to get wrong. A relay booted into a full
                             * 42-suite run built one of the two reports its startup rules owed and abandoned the
                             * other inside ten milliseconds -- the identity being the one abandoned, which is the
                             * single report a manager gets from a node it has never met. See the unit test named
                             * A STARTUP RULE IS NOT SPENT BY A BUSY RADIO. */
                            if ((uint32_t)(now_ms - n->sched_try_ms[ri][j]) >= (uint32_t)IOTDATA_NODE_SCHEDULE_TRY_INTERVAL_MS) {
                                n->sched_try_ms[ri][j] = now_ms;
                                if (++n->sched_tries[ri][j] >= (uint8_t)IOTDATA_NODE_SCHEDULE_TRIES) {
                                    n->sched_tries[ri][j] = 0;
                                    n->sched_last_ms[ri][j] = now_ms;
                                    n->sched_stamped[slot / 32u] |= (uint32_t)1u << (slot % 32u);
                                    _iotdata_node_sched_pend(n, slot, false);
                                }
                            }
                        }
                    }
            _iotdata_node_sched_rearm(n, now_ms);
            return sent;
        }
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_SCHEDULE_H */
