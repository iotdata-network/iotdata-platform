#ifndef IOTDATA_NODE_DIAGNOSTICS_H
#define IOTDATA_NODE_DIAGNOSTICS_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_diagnostics.h - what a node RECORDED: the single source of truth for DIAGNOSTICS.
//
// THE CORE, AND THE ADDITIONS BESIDE IT (2026-12-03). This file is the recorder and the ONE record
// every node shares; every other KIND of record is a sibling file, named for its subject:
//
//     iotdata_node_diagnostics_power.h    PWE/PWS/PWD    -- rails, and what they are doing
//     iotdata_node_diagnostics_frame.h    FRX/FTX        -- every frame off the air, and onto it
//     iotdata_node_diagnostics_node.h     ND/NDC/NDS/NDT -- what the node PLATFORM itself did
//
// THREE, and all three MANDATORY: they are included by iotdata_node_platform.h, which is the only
// file allowed to include a node header, and no application names one. There was a fourth for an
// afternoon -- iotdata_node_diagnostics_battery.h, a PRODUCER rather than a definer of records --
// and it folded into power.h once the board facts it read (BATTERY_TYPE, PIN_BATTERY_ADC, the
// divider, the two thresholds) were made into ARGUMENTS instead of dependencies. What is left of it
// lives in the application that owns the board, which is a struct and six lines.
//
// An addition owns its structs, its codec pair, its struct configs and its two call layers (one
// against any handle, one against the singleton, with compiled-out stubs so no call site needs an
// #if). It shares only the field walkers at the foot of this file. The core knows about none of
// them, which is the point: a node that records no power compiles none of it.
//
// THE ADAPTER binds the blackbox recorder (iotdata-depend/blackbox) to iotdata: the backend for
// this platform, the clock, and the one record type every node shares -- a lifecycle event.
//
// THE RECORDER is the scaffolding each app used to carry itself: a pool, a handle, a config, a
// did-it-start flag, start/event/flush, a tick, the node's DIAGNOSTICS and CONTROL hooks, and the
// console words. Three apps had ~60 near-identical lines of it, and they had drifted -- one flushed
// on a timer and two by hand, two declared the blackbox capability in VERSION and one did not, and
// none of them guarded a handle whose backend had failed to initialise. Turning the recorder on is
// now one #define.
//
//     #define IOTDATA_NODE_DIAGNOSTICS 2            /* before including this header */
//     ...
//     iotdata_node_diagnostics_begin(reason, cold); /* once, at startup */
//     iotdata_node_diagnostics_tick(now_ms);        /* each loop pass; flushes on its own schedule */
//
// and the node's hooks are iotdata_node_diagnostics_pull / _control / _control_actions, passed
// straight to node_begin or into an iotdata_node_params_t.
//
// EVERY app-facing call COMPILES TO NOTHING when IOTDATA_NODE_DIAGNOSTICS is 0. They are functions
// rather than macros so that the disabled build still type-checks its call sites -- a macro that
// expands to ((void)0) accepts arguments that no longer exist. Nothing in an application needs an
// #if around it.
//
// A NULL BACKEND IS NOT A DISABLED RECORDER. blackbox_init leaves a NULL backend inside a non-NULL
// handle when it fails -- no `diag` partition, an unwritable path -- and everything downstream
// dereferences it. That is a boot fault, not a degradation, and it is guarded once here instead of
// at each of the ten places that reach the store.
//
// SINGLETON, ON PURPOSE. One recorder per board, because the records are the board's: a simulator
// standing up eight virtual sensors has one log, and a request to any of its stations reads it.
// Include this in the app's unity TU, as its predecessor required.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Off unless an application says otherwise. The value chooses how far a record survives:
     0  off, compiled out entirely
     1  RAM only    -- an RTC_NOINIT ring: survives deep sleep and a watchdog or panic reset, but
                       not a power cycle
     2  RAM backed  -- the ring is written through to the `diag` partition on esp32, or to a file
                       on a host, so records outlive a power loss
   A host application whose recorder is configured at RUN TIME -- the gateway, out of its config
   file -- still uses the recorder below: see iotdata_node_diagnostics_begin_conf. It used to be
   told to leave this at 0 and drive a handle of its own, which is how the gateway ended up with
   two recorders, one of them dormant, and a tick of its own that read the wall clock. */
#ifndef IOTDATA_NODE_DIAGNOSTICS
#define IOTDATA_NODE_DIAGNOSTICS 0
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE ADAPTER: backend, sizes and clock
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * WHERE THE RECORDS GO, asked as a capability rather than as a platform. Level 1 is the ring alone;
 * level 2 writes it through to whatever durable store the platform in front of us has, and
 * d_platform_<platform>.h is what says which that is. An application that wants something else
 * defines BLACKBOX_PERSIST itself and none of this runs.
 */
#ifndef BLACKBOX_PERSIST
#if IOTDATA_NODE_DIAGNOSTICS >= 2
#if defined(D_PERSIST_STORE_PARTITION)
#define BLACKBOX_PERSIST BLACKBOX_PERSIST_ESP_FLASH
#elif defined(D_PERSIST_STORE_FILE)
#define BLACKBOX_PERSIST BLACKBOX_PERSIST_FILE
#else
#define BLACKBOX_PERSIST BLACKBOX_PERSIST_NONE /* nowhere durable: the ring is all there is */
#endif
#else
#define BLACKBOX_PERSIST BLACKBOX_PERSIST_NONE /* the reset-surviving ring, and nothing behind it */
#endif
#endif

#ifndef IOTDATA_NODE_BLACKBOX_POOL_SZ
#ifdef D_PERSIST_POOL_SZ_DEFAULT
#define IOTDATA_NODE_BLACKBOX_POOL_SZ D_PERSIST_POOL_SZ_DEFAULT
#else
#define IOTDATA_NODE_BLACKBOX_POOL_SZ 2048u /* the smaller of the two: a ring that fits anywhere */
#endif
#endif

#ifndef BLACKBOX_CLOCK
#define BLACKBOX_CLOCK iotdata_node_blackbox_clock
#endif

/* HOW MUCH OF A LINE A RECORD'S FIELDS MAY ACTUALLY USE, and it is NOT the `n` an encoder is
 * handed. blackbox_insert gives the encoder a buffer of BLACKBOX_LINE_MAX, and then composes
 * "tag,clock,payload\n" into a buffer of the SAME size -- so a payload that fit its own buffer can
 * still overflow the line, and an over-long line is DROPPED (counted in `dropped`, which nothing
 * reads at the moment it matters). Every record that exists today is far short of this; the frame
 * records are the first that can approach it, which is what made it worth naming.
 *
 * The clock is the run-ordered "seq:up_ms", two uint32 in decimal plus the colon = 21 at its very
 * widest, and the wall-clock alternative is a 13-digit millisecond epoch, so 21 bounds both. */
#define IOTDATA_NODE_BB_CLOCK_MAX   21u
#define IOTDATA_NODE_BB_PAYLOAD_MAX ((size_t)BLACKBOX_LINE_MAX - (BLACKBOX_TAG_MAX + 1u) - (IOTDATA_NODE_BB_CLOCK_MAX + 1u) - 1u)

/* stb-style: BLACKBOX_IMPLEMENTATION must be set BEFORE the first blackbox.h include. */
#ifdef IOTDATA_NODE_BLACKBOX_IMPLEMENTATION
#ifndef BLACKBOX_IMPLEMENTATION
#define BLACKBOX_IMPLEMENTATION
#endif
#endif
#include "blackbox.h"

/* -------- the one shared record: a lifecycle event -------------------------------------------- */
typedef enum {
    IOTDATA_NODE_BB_LC_BOOT = 0, /* cold boot / power-on                     */
    IOTDATA_NODE_BB_LC_START,    /* app started (post-init)                  */
    IOTDATA_NODE_BB_LC_STOP,     /* app stopping / shutdown                  */
    IOTDATA_NODE_BB_LC_SLEEP,    /* entering (deep) sleep                    */
    IOTDATA_NODE_BB_LC_WAKE,     /* woke from sleep                          */
    IOTDATA_NODE_BB_LC_RESET,    /* reset (reason in `reason`)               */
    IOTDATA_NODE_BB_LC_ERROR,    /* error / fault (code in `reason`)         */
} iotdata_node_bb_lc_event_t;

// @blackbox tag=LC
typedef struct {
    uint8_t event;
    uint8_t reason;
} iotdata_node_bb_lifecycle_t;

extern const blackbox_struct_config_t iotdata_node_blackbox_config_lifecycle;

/* iotdata_node_blackbox_clock (the BLACKBOX_CLOCK hook) is already forward-declared by blackbox.h. */

/* Seed the clock. Call ONCE before blackbox_init(). The clock's `seq` lives in the reset-surviving
 * domain, so this zeroes it on a cold start -- detected with a magic word, and see the
 * implementation for why a reset-reason test cannot do that job. iotdata_node_diagnostics_begin
 * calls it, so an app driving the singleton never needs to. */
void iotdata_node_blackbox_begin(void);

/* The alternative BLACKBOX_CLOCK: wall clock milliseconds, for records that will be read beside
   something else's log. An application chooses it with `#define BLACKBOX_CLOCK
   iotdata_node_blackbox_clock_wall` before this header; the default is the run-ordered one above,
   which needs no clock to be set and is the same on every platform.

   THE SUPPRESSION IS LOAD-BEARING. blackbox.h forward-declares whatever name BLACKBOX_CLOCK
   expands to, so in an application that selected THIS one, that declaration and this one are the
   same declaration twice and -Wredundant-decls refuses the build -- which is exactly how the
   gateway broke. The preprocessor cannot compare a macro against an identifier, so the duplicate
   cannot be avoided, only excused: for this one line, and for no other. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wredundant-decls"
int iotdata_node_blackbox_clock_wall(char *out, size_t n);
#pragma GCC diagnostic pop

/* Convenience: record a lifecycle event against any handle. */
static inline int iotdata_node_blackbox_lifecycle(blackbox_handle_t *h, iotdata_node_bb_lc_event_t ev, uint8_t reason) {
    return blackbox_insert(h, &iotdata_node_blackbox_config_lifecycle, &(const iotdata_node_bb_lifecycle_t){ (uint8_t)ev, reason });
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE RECORDER
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Where a line of output goes. The same seam the rest of the framework uses: nothing here logs on
   its own, the application says where a line belongs. It is a CURRENT emitter rather than an
   argument on every call because that is how it is actually used -- a node points it at the log
   and a console points it at itself for the length of one command, and a store dumped a chunk per
   loop pass outlives whichever call started it. */
typedef void (*iotdata_node_diagnostics_emit_fn)(const char *line);

/* A lifecycle event's `reason` is ONE BYTE, and an application usually has a wider counter to put
   in it. Narrow it through here rather than with a cast: a cast turns 300 failures into 44, which
   reads as a smaller problem than it is, where a pegged 255 reads as "at least this many". The old
   BLACKBOX_EVENT macro cast internally, which is why no call site had to think about it. */
static inline uint8_t iotdata_node_diagnostics_reason(const uint32_t count) {
    return (uint8_t)((count > 255u) ? 255u : count);
}

#if IOTDATA_NODE_DIAGNOSTICS

#ifndef IOTDATA_NODE_DIAGNOSTICS_PARTITION
#define IOTDATA_NODE_DIAGNOSTICS_PARTITION "diag" /* esp32: the partition label. host: the file path. */
#endif
#ifndef IOTDATA_NODE_DIAGNOSTICS_FLUSH
#define IOTDATA_NODE_DIAGNOSTICS_FLUSH BLACKBOX_FLUSH_BATCH_TIME
#endif
#ifndef IOTDATA_NODE_DIAGNOSTICS_FLUSH_MS
#define IOTDATA_NODE_DIAGNOSTICS_FLUSH_MS 60000u /* only consulted by the BATCH_TIME policy */
#endif
/* HOW MANY RECORDS THE STORE KEEPS, as a BUILD-TIME ceiling. 0 is unbounded, and unbounded on the
   esp-flash backend means "as many as the partition holds" -- measured on the bench, 15000 and
   still climbing, because a dump WRITES records while it reads them. That second part is inherent:
   if the recorder is capturing the tags a dump produces then a dump records itself, and an operator
   has to know that. What must not be inherent is the store having no ceiling but the hardware's,
   because a dump's airtime is proportional to its record count and that airtime is a shared radio.
 *
 * SO A BUILD SHIPS A CEILING AND AN OPERATOR MOVES IT: this default, overridable per app in
 * iotdata_config.h, and the BLACKBOX_MAX_RECORDS config row (0x49) over the air for a node already
 * in the field. 4000 is chosen to be a few minutes of dump rather than an hour, and to sit well
 * inside the smallest diag partition in the tree; a node that wants the whole partition sets 0
 * deliberately rather than getting it by omission, which is how every node got it until now. */
#ifndef IOTDATA_NODE_DIAGNOSTICS_MAX_RECORDS
#define IOTDATA_NODE_DIAGNOSTICS_MAX_RECORDS 4000u
#endif
#ifndef IOTDATA_NODE_DIAGNOSTICS_MAX_BYTES
#define IOTDATA_NODE_DIAGNOSTICS_MAX_BYTES 0u /* the RAM stage's byte bound; the flash log is sized by sectors */
#endif
/* Whether this node services DIAGNOSTICS_DUMP, which prints the store on the node's own console.
   ON by default -- every node has one, and a sensor on the bench over USB is exactly when you want
   it. The obligation that comes with it is iotdata_node_diagnostics_tick() every loop pass: a dump
   is drained a chunk at a time, so a node that advertises DUMP and never ticks accepts the command
   and then produces nothing. Turn it OFF on a node that cannot tick -- and it then disappears from
   the advertised list as well as the handler, so the node is not promising what it will not do. */
#ifndef IOTDATA_NODE_DIAGNOSTICS_DUMP
#define IOTDATA_NODE_DIAGNOSTICS_DUMP 1
#endif
#ifndef IOTDATA_NODE_DIAGNOSTICS_DUMP_CHUNK
#define IOTDATA_NODE_DIAGNOSTICS_DUMP_CHUNK 16 /* records per loop pass, so a dump cannot stall the loop */
#endif
#ifndef IOTDATA_NODE_DIAGNOSTICS_STAT_MAX
#define IOTDATA_NODE_DIAGNOSTICS_STAT_MAX 192
#endif
/* Room for the store's name when it is given at run time: a partition label is tiny, a path is
   not, and a path that was silently truncated would write the records to the wrong file. */
#ifndef IOTDATA_NODE_DIAGNOSTICS_PERSIST_MAX
#define IOTDATA_NODE_DIAGNOSTICS_PERSIST_MAX 256u
#endif
/* Whether a DEVICE records from boot. ON in a development build, OFF in a release one (D_BUILD_RELEASE):
   compiled in and advertised either way, but a field node does not record until it is told to --
   and until then the recorder is not STARTED at all, because on ESP_FLASH starting is a scan of the
   whole partition, and a node that deep sleeps starts at every wake. A host says for itself, through
   iotdata_node_diagnostics_begin_conf. */
#ifndef IOTDATA_NODE_DIAGNOSTICS_ENABLED
#if defined(D_BUILD_RELEASE) && D_BUILD_RELEASE
#define IOTDATA_NODE_DIAGNOSTICS_ENABLED false
#else
#define IOTDATA_NODE_DIAGNOSTICS_ENABLED true
#endif
#endif

/* RTC_NOINIT_ATTR, so the pool survives a reset and a panic is still readable afterwards. No
   platform test and no esp_attr.h include: the attribute comes from the includer's d_platform_*
   header, where it is the real thing on esp32 and nothing at all on a host -- which is exactly the
   difference, since a host that restarts has no RTC domain to survive in. */
static RTC_NOINIT_ATTR char _iotdata_node_diagnostics_pool[IOTDATA_NODE_BLACKBOX_POOL_SZ];
static blackbox_handle_t _iotdata_node_diagnostics_handle;
static bool _iotdata_node_diagnostics_ready = false;
static char _iotdata_node_diagnostics_line[IOTDATA_NODE_DIAGNOSTICS_STAT_MAX];
static char _iotdata_node_diagnostics_rec[BLACKBOX_LINE_MAX];
static uint32_t _iotdata_node_diagnostics_ticked_ms = 0;
static iotdata_node_diagnostics_emit_fn _iotdata_node_diagnostics_emit = NULL;

static struct {
    bool active;
    size_t cursor;
    int count;
    uint32_t budget; /* records this dump may still read: see iotdata_node_diagnostics_budget */
} _iotdata_node_diagnostics_dump;

/* NOT const, because iotdata_node_diagnostics_begin_conf writes it before init. The handle keeps a
   POINTER to this, so it has to be here and not on anybody's stack. */
static blackbox_config_t _iotdata_node_diagnostics_config = {
    .pool = _iotdata_node_diagnostics_pool,
    .pool_sz = sizeof(_iotdata_node_diagnostics_pool),
    .flush = IOTDATA_NODE_DIAGNOSTICS_FLUSH,
    .flush_ms = IOTDATA_NODE_DIAGNOSTICS_FLUSH_MS,
    .persist_arg = IOTDATA_NODE_DIAGNOSTICS_PARTITION,
    .enabled = IOTDATA_NODE_DIAGNOSTICS_ENABLED,
    .max_records = IOTDATA_NODE_DIAGNOSTICS_MAX_RECORDS,
    .max_bytes = IOTDATA_NODE_DIAGNOSTICS_MAX_BYTES,
};

/* And the store's name is copied in, for the same reason: the FILE backend keeps the POINTER it is
   given rather than a copy of the string, so a path composed on a caller's stack would dangle the
   moment that caller returned. Copying it here means a caller may compose one and forget it. */
static char _iotdata_node_diagnostics_persist[IOTDATA_NODE_DIAGNOSTICS_PERSIST_MAX];

/* True once the store exists. Everything below asks first, because a failed init leaves a handle
   whose backend is NULL, and reaching through it faults rather than doing nothing. */
/* Where output goes from now on; returns what it was, so a console can put it back. NULL discards,
   which is what a node with nowhere to print wants. */
static inline iotdata_node_diagnostics_emit_fn iotdata_node_diagnostics_emit_set(const iotdata_node_diagnostics_emit_fn fn) {
    const iotdata_node_diagnostics_emit_fn was = _iotdata_node_diagnostics_emit;
    _iotdata_node_diagnostics_emit = fn;
    return was;
}

static inline void _iotdata_node_diagnostics_say(const char *const line) {
    if (_iotdata_node_diagnostics_emit)
        _iotdata_node_diagnostics_emit(line);
}

static inline bool iotdata_node_diagnostics_ready(void) {
    return _iotdata_node_diagnostics_ready;
}

/* For records of an application's own kind: blackbox_insert(iotdata_node_diagnostics_handle(), ...).
   NULL when the recorder did not start, which a caller must check as it would any handle. */
static inline blackbox_handle_t *iotdata_node_diagnostics_handle(void) {
    return _iotdata_node_diagnostics_ready ? &_iotdata_node_diagnostics_handle : NULL;
}

/* Start the recorder and log why we are running. `cold` distinguishes a boot from a wake, which is
   the difference between the two lifecycle events a sleeping node alternates between. Returns
   false if the store could not be opened -- worth logging, but never fatal: a node with no
   recorder still answers a diagnostics request, emptily. */
/* PERSIST WHAT IS STAGED ON THE WAY OUT, ONCE, FOR EVERY RESTART PATH THERE IS.
 *
 * The default policy is BLACKBOX_FLUSH_BATCH_TIME at 60s, which is the right trade on a flash-backed
 * store -- a write per record would cost wear and milliseconds for no reader's benefit. The price is
 * that up to a minute of records live only in the pool, and a restart that does not flush loses
 * them.
 *
 * MEASURED ON THE BENCH, 2026-12-04: ten records in, four back after a commanded restart. The node
 * CONTROL reboot flushes (relay app.c), and the CONSOLE's `boot` does not -- console_restart() in
 * d_console_esp32.h flushes stdout and calls esp_restart(). Two reboot paths, one of them correct,
 * which is the same shape as finding 35. Registering the flush as a shutdown handler fixes all of
 * them at once and keeps the knowledge in ONE place: an OTA's restart and any path added later are
 * covered without being told. See doc/node.md finding 43.
 *
 * IT IS NOT A PANIC HOOK. Nothing runs on a panic or a watchdog, by design -- that is what the
 * RTC_NOINIT pool is for, and whether a flash-backed store actually recovers it is finding 44. */
#if defined(D_PLATFORM_HAS_SHUTDOWN_HOOK)
static void _iotdata_node_diagnostics_on_shutdown(void) {
    if (_iotdata_node_diagnostics_ready)
        (void)blackbox_flush(&_iotdata_node_diagnostics_handle);
}
#endif

static inline bool _iotdata_node_diagnostics_start(const iotdata_node_bb_lc_event_t ev, const uint8_t reason) {
    iotdata_node_blackbox_begin(); /* seed the clock BEFORE init: see the note on the magic word */
    if ((_iotdata_node_diagnostics_ready = (blackbox_init(&_iotdata_node_diagnostics_handle, &_iotdata_node_diagnostics_config) == 0))) {
        (void)iotdata_node_blackbox_lifecycle(&_iotdata_node_diagnostics_handle, ev, reason);
#if defined(D_PLATFORM_HAS_SHUTDOWN_HOOK)
        (void)esp_register_shutdown_handler(_iotdata_node_diagnostics_on_shutdown);
#endif
    }
    return _iotdata_node_diagnostics_ready;
}

static inline bool iotdata_node_diagnostics_begin(const uint8_t reason, const bool cold) {
    if (!_iotdata_node_diagnostics_config.enabled)
        return true; /* off from boot, by choice, not failure: started only when asked to be -- see IOTDATA_NODE_DIAGNOSTICS_ENABLED */
    return _iotdata_node_diagnostics_start(cold ? IOTDATA_NODE_BB_LC_BOOT : IOTDATA_NODE_BB_LC_WAKE, reason);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// A RECORDER CONFIGURED AT RUN TIME, FOR A HOST THAT IS TOLD WHERE TO PUT IT
//
// A device's recorder is settled when the firmware is built: the partition is in the partition
// table, the pool is in RTC RAM, and the flush policy is a property of how that node sleeps. A
// host is not. The gateway is told its directory, its bounds and whether to record at all, out of
// the same config file as everything else, and none of that is knowable at compile time.
//
// SO THE CONFIG IS WRITTEN ONCE, HERE, BEFORE init -- not held by the caller. It used to be the
// caller's, which meant the caller also owned the handle, the pool and the tick, and a second
// recorder existed in parallel with this one. What it kept was a pool, a 512-byte path and a
// clock; what it got wrong was the clock. There is one recorder on a node, and this is how an
// application that cannot name its store at compile time still uses it.
//
// THE LIFECYCLE EVENT IS THE CALLER'S TO NAME, unlike iotdata_node_diagnostics_begin, which infers
// BOOT or WAKE from `cold`. Neither is right for a process: a gateway that restarts has not booted
// anything and has not woken from anything, it has STARTed, and the host it runs on may have been
// up for months. The caller knows which of those happened and this cannot.
//
// A TRUNCATED PATH IS A REFUSAL, not a shrug. Records written to a path that is nearly the one
// asked for are records nobody will look for, so an over-long one fails to start and says so --
// the same verdict as an unwritable directory, which is what it amounts to.
// -----------------------------------------------------------------------------------------------------------------------------------------

typedef struct {
    bool enabled;            /* whether to record at all; blackbox_enable still moves it later    */
    const char *persist_arg; /* FILE: the path. ESP_FLASH: the partition label. Copied, not kept.  */
    blackbox_flush_t flush;
    uint32_t flush_ms;               /* BATCH_TIME only                                         */
    uint32_t max_records, max_bytes; /* 0 = unbounded on that axis                              */
    uint8_t generations;             /* FILE at max_bytes: how many rotated backups to keep     */
} iotdata_node_diagnostics_conf_t;

static inline bool iotdata_node_diagnostics_begin_conf(const iotdata_node_diagnostics_conf_t *const conf, const iotdata_node_bb_lc_event_t ev, const uint8_t reason) {
    if (conf) {
        const char *const arg = conf->persist_arg ? conf->persist_arg : IOTDATA_NODE_DIAGNOSTICS_PARTITION;
        if (strlen(arg) < sizeof(_iotdata_node_diagnostics_persist)) {
            _iotdata_node_diagnostics_config.flush = conf->flush;
            _iotdata_node_diagnostics_config.flush_ms = conf->flush_ms;
            _iotdata_node_diagnostics_config.max_records = conf->max_records;
            _iotdata_node_diagnostics_config.max_bytes = conf->max_bytes;
            _iotdata_node_diagnostics_config.generations = conf->generations;
            _iotdata_node_diagnostics_config.persist_arg = snprintf_inline(_iotdata_node_diagnostics_persist, sizeof(_iotdata_node_diagnostics_persist), "%s", arg);
            _iotdata_node_diagnostics_config.enabled = conf->enabled;
            return _iotdata_node_diagnostics_start(ev, reason);
        } else
            _iotdata_node_diagnostics_ready = false;
    }
    return false;
}

/* The store's name as it was actually opened, for the line an application logs at startup. */
static inline const char *iotdata_node_diagnostics_persist_arg(void) {
    return _iotdata_node_diagnostics_config.persist_arg;
}

/* STOPPING, which only a host does. A device's recorder ends when the power does, and there is
   nothing to hand back; a process exits, and the backend it opened was a malloc. Records the event
   first, then flushes, so the last thing in the store is the fact that the store was closed
   properly -- which is how a reader tells a clean shutdown from the kill that left no such line. */
static inline void iotdata_node_diagnostics_end(const iotdata_node_bb_lc_event_t ev, const uint8_t reason) {
    if (_iotdata_node_diagnostics_ready) {
        (void)iotdata_node_blackbox_lifecycle(&_iotdata_node_diagnostics_handle, ev, reason);
        (void)blackbox_flush(&_iotdata_node_diagnostics_handle);
        blackbox_deinit(&_iotdata_node_diagnostics_handle);
        _iotdata_node_diagnostics_ready = false;
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_diagnostics_event(const iotdata_node_bb_lc_event_t ev, const uint8_t reason) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_lifecycle(&_iotdata_node_diagnostics_handle, ev, reason);
}

static inline void iotdata_node_diagnostics_flush(void) {
    if (_iotdata_node_diagnostics_ready)
        (void)blackbox_flush(&_iotdata_node_diagnostics_handle);
}

static inline void iotdata_node_diagnostics_enable(const bool on) {
    if (_iotdata_node_diagnostics_ready)
        blackbox_enable(&_iotdata_node_diagnostics_handle, on);
    else if (on) { /* off from boot and so never started: start it now, for the rest of this boot */
        _iotdata_node_diagnostics_config.enabled = true;
        (void)_iotdata_node_diagnostics_start(IOTDATA_NODE_BB_LC_START, 0);
    }
}

static inline void iotdata_node_diagnostics_clear(void) {
    if (_iotdata_node_diagnostics_ready) {
        _iotdata_node_diagnostics_dump.active = false; /* a dump in flight has a cursor about to go stale */
        blackbox_clear(&_iotdata_node_diagnostics_handle);
    }
}

/* MOVE THE STORE'S CEILING ON A NODE THAT IS ALREADY RUNNING, and apply it at once rather than at
   the next boot: this is what makes BLACKBOX_MAX_RECORDS (0x49) an operator's control instead of a
   value that is only read while starting up. The build ships a default
   (IOTDATA_NODE_DIAGNOSTICS_MAX_RECORDS); an operator lowers it on a node whose dumps have grown
   too long to air, or raises it on one being investigated.
 *
 * LOWERING IT DISCARDS RECORDS IMMEDIATELY, oldest first -- that is the point of it, and it is why
 * this is not something to apply as a side effect of some other setting. The config row's own
 * description says as much ("records to keep before the oldest goes"). 0 restores "as much as the
 * backend will hold", which on esp-flash is the whole partition.
 *
 * ALSO UPDATES THE CONFIG COPY, so a later restart of the recorder in this same boot (an enable
 * after a disable, which re-reads it) keeps the operator's ceiling rather than reverting to the
 * build's. */
static inline void iotdata_node_diagnostics_bound(const uint32_t max_records, const uint32_t max_bytes) {
    _iotdata_node_diagnostics_config.max_records = max_records;
    _iotdata_node_diagnostics_config.max_bytes = max_bytes;
    if (_iotdata_node_diagnostics_ready)
        blackbox_bound(&_iotdata_node_diagnostics_handle, max_records, max_bytes);
}

/*
 * HOW MANY RECORDS A WALK STARTED NOW MAY READ -- and this one function is the whole of I.11.
 *
 * A PULL IS A WALK, NOT A DRAIN: the records stay and the cursor advances until it catches the
 * write head. So whether a dump ENDS is arithmetic -- records read per frame against records
 * WRITTEN per frame -- and a dump writes: every frame of it records an ND BUILD and an ND
 * TRANSMIT, and the relay's radio seam adds an FTX. Measured on this bench 2026-12-07, with I.21
 * fixed so the frames were correctly sized and nothing else could be blamed: one
 * `report diagnostics` against a 946-record backlog took `reports` 458 -> 880 and the store
 * 2055 -> 2931 in forty-five seconds, i.e. **the dump lost ground twice as fast as it gained it**
 * and did not stop until the node was rebooted. A node in that state answers nothing else, so
 * from outside it is indistinguishable from a dead one.
 *
 * THE FIX IS TO BOUND A WALK BY WHAT WAS THERE WHEN IT WAS ASKED. Snapshot the record count at the
 * start; read at most that many. The records a dump causes are appended AFTER the snapshot, so
 * they are not in it, and the walk terminates in ceil(N/per-frame) frames for any N -- which is
 * the property the old code did not have for ANY N once the margin went negative. They are not
 * lost either: a pull removes nothing, so the next dump reads them from the oldest, as it always
 * did.
 *
 * AND THE RECORDER ALREADY EXPOSED IT. The entry said this needed "the recorder to expose its
 * write head (or a record budget) to the builder ... a cross-repo API addition rather than an
 * edit" -- not so: `blackbox_status().count` IS the record budget, maintained by all three
 * backends (appended, evicted, erased-on-wrap, recovered-at-boot). blackbox is unchanged by this
 * fix. Worth stating because the premise was the reason this entry looked expensive.
 *
 * THE FLUSH IS PART OF THE SNAPSHOT, not a courtesy. On FILE and ESP_FLASH the staged pool is not
 * readable until it is drained, and on ESP_FLASH a drain can ERASE the oldest sector as the log
 * wraps -- which lowers `count`. Snapshot first and the budget could exceed what is readable;
 * flush first and it is exact.
 *
 * WHY IT IS A FREE FUNCTION AND NOT A NUMBER EACH BUILDER WORKS OUT. Three layers build this
 * report -- the platform runtime, `relay_node.h`, `iotdata_gateway_node.h` -- which is I.10, and
 * the budget is POLICY. A layer supplies its cursor and its frame; it does not get to decide what
 * bounds a walk. Same shape as iotdata_node_reset_check (I.19).
 */
static inline uint32_t iotdata_node_diagnostics_budget(void) {
    if (_iotdata_node_diagnostics_ready) {
        (void)blackbox_flush(&_iotdata_node_diagnostics_handle); /* staged records are part of the snapshot */
        blackbox_status_t st;
        if (blackbox_status(&_iotdata_node_diagnostics_handle, &st))
            return st.count;
    }
    return 0u;
}

static inline size_t iotdata_node_diagnostics_pull(size_t *const cursor, uint32_t *const budget, char *const out, const size_t outsize) {
    if (_iotdata_node_diagnostics_ready && cursor != NULL && budget != NULL) {
        if (*cursor == 0u) /* a walk begins: snapshot what is there to read */
            *budget = iotdata_node_diagnostics_budget();
        if (*budget == 0u)
            return 0u; /* spent: STOP, however much has arrived since */
        if (blackbox_pull(&_iotdata_node_diagnostics_handle, cursor, out, outsize) > 0) {
            (*budget)--;
            return strlen(out);
        }
        /* THE STORE ENDED BEFORE THE SNAPSHOT DID, so records were EVICTED from under this walk --
           the other half of I.11, and the reason a cursor can point into the middle of a record
           that no longer exists. Ending the walk is the honest answer: a resync would silently
           skip whatever the eviction took, and a dump quietly missing its oldest records is worse
           than a dump that stops. */
        *budget = 0u;
    }
    return 0;
}

static inline void _iotdata_node_diagnostics_tick(const uint32_t now_ms) {
    if (_iotdata_node_diagnostics_ready) {
        if (_iotdata_node_diagnostics_ticked_ms == 0)
            _iotdata_node_diagnostics_ticked_ms = now_ms;
        blackbox_tick(&_iotdata_node_diagnostics_handle, now_ms - _iotdata_node_diagnostics_ticked_ms);
        _iotdata_node_diagnostics_ticked_ms = now_ms;
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// READING IT BACK
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_diagnostics_stat(void) {
    if (_iotdata_node_diagnostics_ready) {
        blackbox_status_t st;
        if (blackbox_status(&_iotdata_node_diagnostics_handle, &st)) {
            (void)blackbox_status_str(&st, BLACKBOX_STATUS_ALL, _iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line));
            _iotdata_node_diagnostics_say(_iotdata_node_diagnostics_line);
        }
    } else
        _iotdata_node_diagnostics_say("diag: unavailable (recorder did not start)");
}

static inline void iotdata_node_diagnostics_dump_start(void) {
    if (_iotdata_node_diagnostics_ready) {
        _iotdata_node_diagnostics_dump.cursor = 0;
        _iotdata_node_diagnostics_dump.count = 0;
        /* BOUNDED BY WHAT IS THERE NOW (I.11). A console dump writes too -- an NDC for the verb
           that started it, and whatever the node does while it drains -- so without this the walk
           chases its own tail on a busy node exactly as the over-air one did. It flushes. */
        _iotdata_node_diagnostics_dump.budget = iotdata_node_diagnostics_budget();
        _iotdata_node_diagnostics_dump.active = true;
        _iotdata_node_diagnostics_say(snprintf_inline(_iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line), "diag: dump begin (%lu record(s))", (unsigned long)_iotdata_node_diagnostics_dump.budget));
    } else
        _iotdata_node_diagnostics_say("diag: unavailable (recorder did not start)");
}

static inline bool iotdata_node_diagnostics_pump(void) {
    if (_iotdata_node_diagnostics_ready && _iotdata_node_diagnostics_dump.active) {
        for (int i = 0; i < IOTDATA_NODE_DIAGNOSTICS_DUMP_CHUNK; i++) {
            /* THE SNAPSHOT IS SPENT, however much has arrived since: that is the termination this
               walk did not have. `short` tells the two endings apart -- a store that ran out early
               means records were EVICTED from under the walk, and a reader has to be able to see
               that rather than read a dump that is quietly missing its oldest records. */
            const bool spent = (_iotdata_node_diagnostics_dump.budget == 0u);
            if (spent || blackbox_pull(&_iotdata_node_diagnostics_handle, &_iotdata_node_diagnostics_dump.cursor, _iotdata_node_diagnostics_rec, sizeof(_iotdata_node_diagnostics_rec)) <= 0) {
                _iotdata_node_diagnostics_say(snprintf_inline(_iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line), "diag: dump end (%d record(s)%s)", _iotdata_node_diagnostics_dump.count,
                                                              spent ? "" : ", short: the store lost records while it was read"));
                _iotdata_node_diagnostics_dump.active = false;
                return false;
            }
            _iotdata_node_diagnostics_dump.budget--;
            _iotdata_node_diagnostics_say(_iotdata_node_diagnostics_rec);
            _iotdata_node_diagnostics_dump.count++;
        }
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
// THE ONE CALL AN APP MAKES: ONCE A PASS, AND FIRST
//
// Everything above is reachable on its own, and an app should reach for none of it. This is the
// whole obligation: call it once per pass of the main loop, as the first thing in the pass, with
// the now_ms the rest of the pass is working to.
//
// IT IS ONE FUNCTION BECAUSE IT WAS TWO AND THAT WAS A TRAP. The clock-and-canary half and the
// dump-draining half have nothing to do with each other, so an app would wire up whichever one it
// happened to think of -- and two of them wired up only the drain, which meant the guard bands
// were never checked and `diag stat` reported uptime=0 for the life of the node. Neither one
// failed loudly, because neither one is load-bearing until the day it is. There is now nothing to
// half-remember.
//
// FIRST IN THE PASS, because the canary check is worth most before this pass's records are
// written rather than after, and because the clock a record is accounted against should be this
// pass's and not the last one's. The cost is that a `diag dump` typed at the console -- which is
// read later in the pass -- starts draining on the next one, which is milliseconds away.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* DECLARED HERE AND DEFINED BELOW, beside the inject seam and the fill pattern it needs -- both of
   which live past this point in the file. Reordering the file to avoid one forward declaration
   would move three working blocks to make one new one read in sequence. */
static inline void _iotdata_node_diagnostics_burst_tick(uint32_t now_ms);


static inline void iotdata_node_diagnostics_tick(const uint32_t now_ms) {
    _iotdata_node_diagnostics_tick(now_ms);          /* the clock, and the pool's guard bands */
    (void)iotdata_node_diagnostics_pump();           /* and one chunk of a dump, if one is running */
    _iotdata_node_diagnostics_burst_tick(now_ms);    /* and one probe frame, if a burst is armed */
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE NODE'S CONTROL KEYS
//
// What a device with a recorder accepts over the air, and the one handler for it. ENABLE and CLEAR
// are always here; DUMP is too unless IOTDATA_NODE_DIAGNOSTICS_DUMP is off, in which case it is absent
// from BOTH the advertised list and the handler -- a node that advertises a key it will not service
// sends whoever asked on a wild goose chase.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* (subject, action) PAIRS, which is the shape the inventory emits and the shape a command takes on
   the wire -- so advertising one and sending one cannot drift apart. */
/* THE PAIRS AS A MACRO, so an app can SPLICE them into an array of its own rather than copy them
   into one at run time. A node with two modules that both answer control keys has to advertise the
   union of them, and there is no way to concatenate two arrays at compile time in C -- so every
   such app had a mutable array, two copy loops and a count assigned at startup. Five of them did,
   identically, and the failure mode was silent: forget the init and the node advertises pairs of
   zeroes, which reads as a node that answers subject 0 action 0 and nothing else.
 *
 * Spliced instead, the array is `static const`, the count is a sizeof, and there is nothing left to
 * forget. The trailing comma is deliberate and is what makes two of these sit next to each other. */
/* AND INJECT, WHICH A NODE MUST ADVERTISE BEFORE IT CAN BE ASKED. A word in the control table and a
   handler in the app are NOT enough: an action absent from these pairs is counted unknown by the
   node layer and the handler is never reached. Measured the hard way -- the gateway logged
   `ctrl{req=1, bad=0}` for a diag-inject it then did nothing about, which is the worst shape of
   failure available: accepted, not refused, and not done. Four places have to agree for a control
   word to work (this list, the C vocabulary table, the JS tool's table, and the handler), and only
   two of them have a guard. */
#define IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTION_PAIRS \
    IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_ENABLE, IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_CLEAR, IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_INJECT, \
        _IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTION_PAIRS_DUMP

#if IOTDATA_NODE_DIAGNOSTICS_DUMP
#define _IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTION_PAIRS_DUMP IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_DUMP,
#else
#define _IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTION_PAIRS_DUMP /* absent from the list as well as the handler */
#endif

/* Kept for an app that advertises nothing else and wants the module's list as it stands. */
static const uint8_t iotdata_node_diagnostics_control_actions[] = { IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTION_PAIRS };
#define IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTIONS_COUNT ((uint8_t)(sizeof(iotdata_node_diagnostics_control_actions) / (2 * sizeof(iotdata_node_diagnostics_control_actions[0]))))

/*
 * RAW BYTES AT THE RADIO -- the seam, shared by a console verb and a control action.
 *
 * A measuring instrument, not a feature. The frame-length fault this exists for is in a TRANSPORT,
 * and a transport cannot be tested through a protocol that rides on it: a content transfer needs
 * offers, a manifest, a store and a working radio, so when it fails it has implicated all five. One
 * known byte count written straight to the radio implicates exactly one thing.
 *
 * THE MODULE OWNS IT, not either caller. `diag send` reaches it at a console; the DIAG_INJECT
 * control action reaches it over the air, which is the only way to ask a SENSOR, since a sensor
 * sleeps and has no console to stand at.
 *
 * IT IS NOT A FRAME. The bytes are whatever was asked for, so the far end will usually fail to
 * decode them -- which is correct and is the point. The question is "how many bytes crossed", and a
 * frame that decoded would answer a different and easier one.
 */
typedef bool (*iotdata_node_diagnostics_inject_fn)(const uint8_t *raw, size_t len);
static iotdata_node_diagnostics_inject_fn _iotdata_node_diagnostics_inject = NULL;
static inline void iotdata_node_diagnostics_inject_set(const iotdata_node_diagnostics_inject_fn fn) {
    _iotdata_node_diagnostics_inject = fn;
}

/* The generated pattern: a function of the offset, so a torn or reordered delivery is visible in a
   hex dump rather than merely wrong. The same shape the content fixtures use. */
static inline uint8_t _iotdata_node_diagnostics_fill(const size_t i) {
    return (uint8_t)((i * 7u + 11u) & 0xFFu);
}

/* -----------------------------------------------------------------------------------------------
 * THE BURST -- the same instrument with a CLOCK, and a frame the far end can COUNT.
 *
 * WHY (Matt, 2026-12-14, designing the radio-layer suite): *"the diag send commands might need
 * some extension e.g. to specify a periodicity/rate/count: e.g. send 20 240 sized frames with a
 * spacing of 500ms between them."* One frame answers "did this size cross"; a radio suite asks
 * "how many of twenty crossed, at what spacing, and at what signal", and that needs a sender with
 * a clock. See iotdata-testing/doc/radio.md for the suite this is the instrument for.
 *
 * IT DOES NOT BLOCK, AND THAT IS NOT AN OPTIMISATION. Twenty frames at 500ms is ten seconds. A
 * console handler that slept through them would stall the app loop, the mesh tick and eventually
 * the watchdog -- and would destroy the measurement at the same time, because A NODE THAT IS NOT
 * RUNNING ITS LOOP IS NOT THE NODE UNDER TEST. The faults this hunts are interactions between the
 * radio and everything else the node is doing, so the loop keeps running and the burst is a state
 * machine ticked from iotdata_node_diagnostics_tick() -- which every class already calls every
 * pass, so no application needs a new call site.
 *
 * TWO FORMS, AND THEY MEASURE DIFFERENT THINGS.
 *
 *   RAW      bytes of fill pattern, not a valid frame. The far end's driver logs what it READ
 *            before it decodes anything, so the pair of numbers -- written, arrived -- is the whole
 *            measurement with no protocol in it. This is what found the 119-byte tear.
 *   FRAME    a real iotdata frame the far end DECODES and COUNTS. Matt: *"it's also probably
 *            useful for us to use iotdata to encode the frames still, since as a side effect then
 *            it also tests the iotdata encode/decode functions."* It does, on every probe.
 *
 * AND THE FRAME FORM NEEDED NO NEW PROTOCOL, which is the finding that made the suite cheap. A
 * frame carrying ONE DISCRIMINATOR TLV (0x08, opaque bytes of arbitrary length) is already in
 * every node's receive mask, and the action a receiver takes on one is, in full, `// ignored`
 * (iotdata_node_runtime.h). So it encodes, it decodes, it moves `stat_rx`, and NOTHING acts on it
 * -- which is exactly "receive frames and do not act upon them" with no new state to go wrong.
 *
 * IT MUST BE A `DOWN` FRAME ADDRESSED TO THE RECEIVER, and that is forced rather than chosen:
 * iotdata_node_on_frame() returns early, with no counter moving, for any frame that is not DOWN or
 * not addressed to this node. IOTDATA_STATION_BROADCAST is the one-to-many form, which makes "do
 * all the devices hear each other" ONE transmission instead of a matrix of them.
 *
 * WHICH COSTS THE SENDER'S IDENTITY, because in a DOWN frame the header's station field is the
 * ADDRESSEE and the sender is anonymous on the wire. So the value carries a four-byte probe header
 * -- sender station, then the frame's index within its burst -- and that pays for itself twice: a
 * concurrent soak can attribute a frame to a sender, and "frame 7 never arrived" is distinguishable
 * from "frame 7 arrived torn".
 *
 * THE SIZE ASKED FOR IS THE SIZE ON THE WIRE. The frame form works backwards from the total: it
 * encodes, measures what came out, corrects by the difference and encodes again. Computing the
 * overhead by hand here would duplicate arithmetic that lives in the encoder and would rot the
 * first time a header bit moved.
 *
 * NOTHING IS CLAMPED TO THE RADIO'S CEILING, DELIBERATELY. This platform header must not know a
 * device constant (the seam contract), and a size the radio refuses is better evidence than a size
 * silently reduced: `armed 20, sent 0, refused 20` locates the ceiling, which is a measurement.
 * The `refused` count is why that is safe to say.
 */

#define IOTDATA_NODE_DIAGNOSTICS_BURST_MAX      1000u  /* frames in one burst                      */
#define IOTDATA_NODE_DIAGNOSTICS_BURST_GAP_MAX  60000u /* ms between them                          */
#define IOTDATA_NODE_DIAGNOSTICS_BURST_PROBE    4u     /* sender station BE16, then index BE16     */
#define IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET  0xFFFFu

typedef struct {
    uint16_t armed, sent, refused; /* the DENOMINATOR, and the two ways a frame leaves */
    uint16_t size;                 /* bytes per frame, as asked for                    */
    uint16_t wire;                 /* and as it actually came out -- see below         */
    uint16_t gap_ms;
    uint16_t to;                   /* addressee; _STATION_UNSET means the RAW form     */
    uint32_t next_ms;
    bool running;
} iotdata_node_diagnostics_burst_t;

static iotdata_node_diagnostics_burst_t _iotdata_node_diagnostics_burst = { 0, 0, 0, 0, 0, 0, 0, 0, false };

/* THIS NODE'S OWN STATION, because the probe header must name a sender the wire cannot.
   SET BY THE NODE LAYER AND NOT BY AN APPLICATION: iotdata_node_runtime.h mirrors it here at the
   three places a station is ever set (init, restore, adopt), so it cannot be forgotten by a new
   application and cannot go stale when a station is adopted over the air.
   UNSET IS A REFUSAL AND NOT A ZERO. A build that never set it refuses to arm the frame form and
   says why, rather than transmitting a thousand probes claiming to come from station 0x000 -- a
   wrong answer wearing the shape of an answer is the failure mode this project keeps paying for.
   The same reasoning as IOTDATA_NODE_TRACE_HOOKED's static assert, checked at arm time because a
   runtime mirror cannot be checked at compile time. */
static uint16_t _iotdata_node_diagnostics_station = IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET;
static inline void iotdata_node_diagnostics_station_set(const uint16_t station) {
    _iotdata_node_diagnostics_station = station;
}

/* Builds one probe frame into `buf`, sized to `want` bytes EXACTLY where the geometry allows it.
   Returns the length written, or 0. `index` goes in the probe header. */
static inline size_t _iotdata_node_diagnostics_probe(uint8_t *const buf, const size_t size, const uint16_t to, const uint16_t want, const uint16_t index) {
    /* THE VALUE OUTLIVES THE ENCODE, which is not a style choice: iotdata_encode_tlv() RETAINS the
       caller's pointer and reads through it at iotdata_encode_end(). A value staged in a local that
       died would ship dead stack -- this project has made that exact mistake twice. */
    static uint8_t value[IOTDATA_TLV_VALUE_MAX];
    /* THE FLOOR IS THE PROBE HEADER ITSELF, and it is checked with a COMPARISON rather than a
       subtraction. `want - PROBE` is size_t arithmetic: a 6-byte ask gave vlen = 2, which is below
       the 4 bytes the probe header occupies, and the shrink branch below then underflowed
       `vlen - cut` into a value near SIZE_MAX and the fill loop ran off the end of `value`. A
       segfault, found by the unit test added for a COSMETIC reporting fix. Every bound in here is
       now phrased so that nothing is ever subtracted from a value that might be smaller. */
    size_t vlen = (size_t)IOTDATA_NODE_DIAGNOSTICS_BURST_PROBE;
    if ((size_t)want > 2u * (size_t)IOTDATA_NODE_DIAGNOSTICS_BURST_PROBE)
        vlen = (size_t)want - IOTDATA_NODE_DIAGNOSTICS_BURST_PROBE;
    if (vlen > sizeof(value))
        vlen = sizeof(value);
    for (int pass = 0; pass < 2; pass++) {
        iotdata_encoder_t enc;
        size_t out = 0;
        value[0] = (uint8_t)(_iotdata_node_diagnostics_station >> 8);
        value[1] = (uint8_t)(_iotdata_node_diagnostics_station & 0xFFu);
        value[2] = (uint8_t)(index >> 8);
        value[3] = (uint8_t)(index & 0xFFu);
        for (size_t i = IOTDATA_NODE_DIAGNOSTICS_BURST_PROBE; i < vlen; i++)
            value[i] = _iotdata_node_diagnostics_fill(i);
        if (iotdata_encode_begin(&enc, buf, size, 0u, to, (uint16_t)IOTDATA_SEQUENCE_DOWN) != IOTDATA_OK)
            return 0;
        if (iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_DISCRIMINATOR, value, (uint8_t)vlen) != IOTDATA_OK)
            return 0;
        if (iotdata_encode_end(&enc, &out) != IOTDATA_OK || out == 0u)
            return 0;
        /* PASS TWO CORRECTS THE OVERHEAD rather than assuming it. If the first encode came out
           short or long of what was asked for, move the value length by the difference and encode
           again; if that still cannot hit it (the ask is below the floor, or above the budget),
           what comes back is the closest the geometry allows and the caller reports the real size. */
        if (out == (size_t)want || pass == 1)
            return out;
        if (out < (size_t)want) {
            const size_t room = sizeof(value) - vlen;
            const size_t add = (size_t)want - out;
            vlen += (add > room) ? room : add;
        } else {
            const size_t cut = out - (size_t)want;
            /* COMPARED, NEVER SUBTRACTED: `vlen - PROBE` underflows the moment vlen is at the floor,
               and `cut >= that` then reads as false and shrinks vlen into nonsense. */
            if (vlen <= (size_t)IOTDATA_NODE_DIAGNOSTICS_BURST_PROBE + cut)
                return out; /* already at the floor: this is the smallest probe frame there is */
            vlen -= cut;
        }
    }
    return 0;
}

/* ARM. `to` is IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET for the raw form. Returns the reason it
   refused, or NULL when it armed -- a string rather than a bool so every door says the same thing
   for the same refusal, which is the lesson `diag drop` wrote down. */
static inline const char *iotdata_node_diagnostics_burst_arm(const uint16_t to, const uint16_t size, const uint16_t count, const uint16_t gap_ms, const uint32_t now_ms) {
    if (_iotdata_node_diagnostics_inject == NULL)
        return "this node registered no transmitter";
    if (size == 0u || size > IOTDATA_MAX_PACKET_SIZE)
        return "size: 1..256 bytes";
    if (count == 0u || count > IOTDATA_NODE_DIAGNOSTICS_BURST_MAX)
        return "count: 1..1000 frames";
    if (gap_ms > IOTDATA_NODE_DIAGNOSTICS_BURST_GAP_MAX)
        return "gap: 0..60000 ms";
    if (to != IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET && _iotdata_node_diagnostics_station == IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET)
        return "this build never registered its own station -- a probe cannot name its sender";
    _iotdata_node_diagnostics_burst.armed = count;
    _iotdata_node_diagnostics_burst.sent = 0;
    _iotdata_node_diagnostics_burst.refused = 0;
    _iotdata_node_diagnostics_burst.size = size;
    _iotdata_node_diagnostics_burst.wire = 0; /* not known until the first one is built */
    _iotdata_node_diagnostics_burst.gap_ms = gap_ms;
    _iotdata_node_diagnostics_burst.to = to;
    _iotdata_node_diagnostics_burst.next_ms = now_ms; /* the first one goes on the next tick */
    _iotdata_node_diagnostics_burst.running = true;
    return NULL;
}

static inline void iotdata_node_diagnostics_burst_stop(void) {
    _iotdata_node_diagnostics_burst.running = false;
}

static inline bool iotdata_node_diagnostics_burst_running(void) {
    return _iotdata_node_diagnostics_burst.running;
}

/* THE STATE, ALWAYS, AND NEVER AN ACKNOWLEDGEMENT -- the same rule `diag offline` and `diag trace`
   follow, so a bare verb is a safe way to ask what is going on. `armed` is the denominator every
   assertion in the radio suite divides by: a burst that quietly emitted 17 of 20 and said nothing
   would make every count at the far end a measurement of the wrong thing (P.57). */
static inline const char *iotdata_node_diagnostics_burst_str(char *const out, const size_t size) {
    const iotdata_node_diagnostics_burst_t *const b = &_iotdata_node_diagnostics_burst;
    if (b->armed == 0u) {
        (void)snprintf(out, size, "burst: idle");
        return out;
    }
    char who[24];
    if (b->to == IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET)
        (void)snprintf(who, sizeof(who), "raw");
    else if (b->to == (uint16_t)IOTDATA_STATION_BROADCAST)
        (void)snprintf(who, sizeof(who), "frames to ALL");
    else
        (void)snprintf(who, sizeof(who), "frames to %03X", (unsigned)b->to);
    /* THE SIZE REPORTED IS THE SIZE THAT WENT OUT, not the size that was asked for, and the two can
       differ: the frame form works backwards from a total, and below the smallest frame the
       geometry admits there is nothing to subtract -- a 6-byte ask comes out as whatever the header
       and one TLV need. For 15..240 bytes they are identical (the unit suite pins every size in the
       radio sweep), so the parenthesis appears only when it has something to say. Reporting the ASK
       would be reporting the instruction rather than the act, and every count at the far end is
       divided by this number. */
    char asked[24];
    asked[0] = '\0';
    if (b->wire != 0u && b->wire != b->size)
        (void)snprintf(asked, sizeof(asked), " (asked %ub)", (unsigned)b->size);
    (void)snprintf(out, size, "burst: %s, armed %u, sent %u, refused %u, %ub%s every %ums -- %s", who, (unsigned)b->armed, (unsigned)b->sent, (unsigned)b->refused,
                   (unsigned)(b->wire != 0u ? b->wire : b->size), asked, (unsigned)b->gap_ms, b->running ? "RUNNING" : "done");
    return out;
}

/* ONE FRAME PER TICK AT MOST, which is what makes the spacing mean anything: catching up after a
   late tick by emitting two back to back would turn a 500ms pacing test into a back-to-back test
   silently. A late tick makes the gap longer, never shorter, and the radio suite reads the gap it
   ASKED for as a floor rather than a guarantee. */
static inline void _iotdata_node_diagnostics_burst_tick(const uint32_t now_ms) {
    iotdata_node_diagnostics_burst_t *const b = &_iotdata_node_diagnostics_burst;
    if (!b->running || _iotdata_node_diagnostics_inject == NULL)
        return;
    if ((int32_t)(now_ms - b->next_ms) < 0)
        return;
    /* A GAP OF ZERO MEANS BACK TO BACK, IN ONE PASS, and that is a deliberate meaning (2026-12-14).
     *
     * It used to mean "no added delay", which still emitted ONE frame per tick -- so the frames went
     * out one app-loop apart, tens of milliseconds, and the receiver read them as two. That made the
     * one condition I.64 is about UNREPRODUCIBLE on demand: measured, two 15-byte frames at `gap 0`
     * arrived as two separate 15-byte reads.
     *
     * HANDING BOTH TO THE RADIO WITHOUT RETURNING TO THE LOOP is the only way a test can ask for the
     * frames to be adjacent. Whether they then ARRIVE adjacent is the module's business and the whole
     * question -- but the sender has to stop being the reason they are not.
     *
     * BOUNDED BY THE BURST'S OWN COUNT, so this cannot become an unbounded transmit loop: `armed` is
     * capped at IOTDATA_NODE_DIAGNOSTICS_BURST_MAX when the burst is armed, and a caller asking for
     * back-to-back frames is asking for exactly as many as it said. */
    do {
        uint8_t raw[IOTDATA_MAX_PACKET_SIZE];
        size_t len = 0;
        if (b->to == IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET) {
            len = (size_t)b->size;
            for (size_t i = 0; i < len; i++)
                raw[i] = _iotdata_node_diagnostics_fill(i);
        } else
            len = _iotdata_node_diagnostics_probe(raw, sizeof(raw), b->to, b->size, b->sent);
        if (len == 0u || !_iotdata_node_diagnostics_inject(raw, len))
            b->refused++;
        else {
            b->sent++;
            b->wire = (uint16_t)len; /* what the radio was actually handed, which is what gets reported */
        }
    } while (b->gap_ms == 0u && (uint16_t)(b->sent + b->refused) < b->armed);
    b->next_ms = now_ms + b->gap_ms;
    if ((uint16_t)(b->sent + b->refused) >= b->armed) {
        b->running = false;
        char line[128];
        _iotdata_node_diagnostics_say(iotdata_node_diagnostics_burst_str(line, sizeof(line)));
    }
}

/* THE `diag send` GRAMMAR, AND IT LIVES WITH THE BURST RATHER THAN WITH THE CONSOLE (moved here
 * 2026-12-14). It began in iotdata_node_console_diagnostics.h because the console was its only
 * caller -- and then the gateway grew an MQTT door onto the same verb, and the grammar was reachable
 * only by including a CONSOLE header into a ctrl path that must not depend on one (the gateway
 * enforces a header DAG, and that edge would have been a back-edge).
 *
 * MOVING IT WAS THE FIX, NOT RE-PARSING IT AT THE SECOND DOOR. Every symbol this needs -- the say
 * sink, the line buffer, the inject seam, the burst itself -- was already in this file; the function
 * was simply in the wrong one. A copy in the gateway would have been a second definition of
 * `frame <to|all> <bytes> [count] [gap_ms]`, which is the drift control/Makefile's `make check`
 * exists to catch on exactly this vocabulary.
 *
 * It still takes a console's (argc, argv) because that is what BOTH doors have: the console passes
 * its own, and the gateway synthesises `diag send ...` from the words that arrived over MQTT. */
static inline void iotdata_node_diagnostics_send(const int argc, char **const argv, const uint32_t now_ms) {
    uint8_t raw[IOTDATA_MAX_PACKET_SIZE];
    size_t len = 0;
    if (_iotdata_node_diagnostics_inject == NULL) {
        _iotdata_node_diagnostics_say("diag send: this node registered no transmitter");
        return;
    }
    /* `diag send` WITH NO ARGUMENT REPORTS, like `diag offline` and `diag trace` -- and here it
       reports the BURST, because that is the only part of this verb with state to ask about. A bare
       verb must be safe to type when what you want is to know what is going on. */
    if (argc == 2) {
        char line[128];
        _iotdata_node_diagnostics_say(iotdata_node_diagnostics_burst_str(line, sizeof(line)));
        _iotdata_node_diagnostics_say("diag send: <bytes> [count] [gap_ms] | frame <to|all> <bytes> [count] [gap_ms] | raw <hex> | stop");
        return;
    }
    if (!strcmp(argv[2], "stop")) {
        iotdata_node_diagnostics_burst_stop();
        char line[128];
        _iotdata_node_diagnostics_say(iotdata_node_diagnostics_burst_str(line, sizeof(line)));
        return;
    }
    /* `diag send frame <to|all> <bytes> [count] [gap_ms]` -- A REAL IOTDATA FRAME the far end
       decodes and counts (see THE BURST in iotdata_node_diagnostics.h for what is in it and why a
       DISCRIMINATOR carries it). `all` spells the broadcast rather than making anybody remember
       that 0xFFF is the station that means everybody. */
    if (argc >= 4 && !strcmp(argv[2], "frame")) {
        const uint16_t to = !strcmp(argv[3], "all") ? (uint16_t)IOTDATA_STATION_BROADCAST : (uint16_t)strtoul(argv[3], NULL, 16);
        const uint16_t bytes = (argc >= 5) ? (uint16_t)strtoul(argv[4], NULL, 10) : 240u;
        const uint16_t count = (argc >= 6) ? (uint16_t)strtoul(argv[5], NULL, 10) : 1u;
        const uint16_t gap = (argc >= 7) ? (uint16_t)strtoul(argv[6], NULL, 10) : 500u;
        const char *const why = iotdata_node_diagnostics_burst_arm(to, bytes, count, gap, now_ms);
        if (why != NULL) {
            _iotdata_node_diagnostics_say(snprintf_inline(_iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line), "diag send frame: %s", why));
            return;
        }
        char line[128];
        _iotdata_node_diagnostics_say(iotdata_node_diagnostics_burst_str(line, sizeof(line)));
        return;
    }
    /* `diag send <bytes> <count> [gap_ms]` -- the RAW form as a burst. A count is what makes this a
       burst rather than the single frame below; one frame with no count still goes out of the
       original path, synchronously, because that is the instrument the 119-byte tear was measured
       with and nothing is gained by putting a tick between the typing and the bytes. */
    if (argc >= 4 && strcmp(argv[2], "raw") != 0) {
        const uint16_t bytes = (uint16_t)strtoul(argv[2], NULL, 10);
        const uint16_t count = (uint16_t)strtoul(argv[3], NULL, 10);
        const uint16_t gap = (argc >= 5) ? (uint16_t)strtoul(argv[4], NULL, 10) : 500u;
        const char *const why = iotdata_node_diagnostics_burst_arm(IOTDATA_NODE_DIAGNOSTICS_STATION_UNSET, bytes, count, gap, now_ms);
        if (why != NULL) {
            _iotdata_node_diagnostics_say(snprintf_inline(_iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line), "diag send: %s", why));
            return;
        }
        char line[128];
        _iotdata_node_diagnostics_say(iotdata_node_diagnostics_burst_str(line, sizeof(line)));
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
        _iotdata_node_diagnostics_say("diag send: <bytes> [count] [gap_ms] | frame <to|all> <bytes> [count] [gap_ms] | raw <hex> | stop");
        return;
    }
    const bool ok = _iotdata_node_diagnostics_inject(raw, len);
    _iotdata_node_diagnostics_say(
        snprintf_inline(_iotdata_node_diagnostics_line, sizeof(_iotdata_node_diagnostics_line), "diag send: %u byte(s) %s -- first=%02X last=%02X", (unsigned)len, ok ? "handed to the radio" : "REFUSED by the radio", raw[0], raw[len - 1]));
}

/*
 * What to put in a node's config. These are the FUNCTIONS when the recorder is compiled in and
 * NULL when it is not, which is the distinction the node layer reads: a NULL diag hook means this
 * device keeps no diagnostics at all and its report is empty, while a present one that returns
 * nothing means it keeps a blackbox that happens to be empty. Passing the function unconditionally
 * would make every node claim a recorder. Both are usable with no #if at the call site.
 */
#define IOTDATA_NODE_DIAGNOSTICS_PULL    iotdata_node_diagnostics_pull
#define IOTDATA_NODE_DIAGNOSTICS_CONTROL iotdata_node_diagnostics_node_control

static inline bool iotdata_node_diagnostics_control(const uint8_t subject, const uint8_t action, const uint8_t *const args, const uint8_t arglen) {
    /* ENABLE ahead of the ready test: a recorder that is off from boot was never started, and enabling
       it is what starts it */
    if (subject == IOTDATA_NODE_SUBJECT_RECORDER && action == IOTDATA_NODE_ACTION_DIAG_BBOX_ENABLE) {
        const bool on = (arglen >= 1) ? (args[0] != 0u) : true;
        iotdata_node_diagnostics_enable(on);
        _iotdata_node_diagnostics_say(!on ? "diag: disabled" : _iotdata_node_diagnostics_ready ? "diag: enabled" : "diag: enable failed -- the store would not open");
        return true;
    }
    /* INJECT, AND AHEAD OF THE READY TEST TOO -- for a different reason than ENABLE's. Putting raw
       bytes on the radio has nothing to do with whether a recorder opened: it is a transport
       measurement, and a node whose blackbox failed to mount is exactly a node somebody may still
       need to ask this of. Gated on the SEAM instead: a build that registered no inject function
       does not service this and says so by returning false, which is the honest answer.
       WHY IT IS HERE AT ALL (Matt, 2026-12-10): *"while we don't have an over the air path, we could
       ultimately set an over the air command for diag to ask a specific node to inject a frame."*
       This is that path -- and it is the only way to ask a SENSOR, which has no console to type at
       because it sleeps. The console verb `diag send` and this action are two doors on one seam. */
    if (subject == IOTDATA_NODE_SUBJECT_RECORDER && action == IOTDATA_NODE_ACTION_DIAG_INJECT) {
        /* SERVICED EVEN WITH NO RADIO WIRED, and `true` is the honest answer rather than the
           convenient one. This verb is ADVERTISED unconditionally, and the contract the unit suite
           enforces is that a node services exactly what it advertises -- a verb advertised and then
           called unknown sends a manager on a wild goose chase. Recognising the command and saying
           why it cannot be carried out IS servicing it; `false` here would mean "no such verb",
           which is false. */
        if (_iotdata_node_diagnostics_inject == NULL) {
            _iotdata_node_diagnostics_say("diag: inject -- this build wired no radio to inject into");
            return true;
        }
        const size_t want = (arglen >= 1 && args[0] != 0u) ? (size_t)args[0] : (size_t)240;
        uint8_t raw[256];
        const size_t n = (want > sizeof(raw)) ? sizeof(raw) : want;
        for (size_t i = 0; i < n; i++)
            raw[i] = _iotdata_node_diagnostics_fill(i);
        const bool sent = _iotdata_node_diagnostics_inject(raw, n);
        _iotdata_node_diagnostics_say(sent ? "diag: inject -- handed to the radio" : "diag: inject -- REFUSED by the radio");
        return true;
    }
    if (_iotdata_node_diagnostics_ready)
        if (subject == IOTDATA_NODE_SUBJECT_RECORDER)
            switch (action) {
            case IOTDATA_NODE_ACTION_DIAG_BBOX_CLEAR:
                iotdata_node_diagnostics_clear();
                _iotdata_node_diagnostics_say("diag: cleared");
                return true;
#if IOTDATA_NODE_DIAGNOSTICS_DUMP
            case IOTDATA_NODE_ACTION_DIAG_BBOX_DUMP:
                iotdata_node_diagnostics_dump_start();
                return true;
#endif
            default:
                break;
            }
    return false;
}

/* THE RECORDER HAS NO REFUSALS, so this adapter only widens a bool. A build with the recorder
   compiled out registers no handler at all and advertises no keys, which makes "unknown" the
   truthful answer there rather than a shrug -- see WHAT HAPPENED TO IT in iotdata_node_control.h. */
static inline iotdata_node_control_result_t iotdata_node_diagnostics_node_control(__attribute__((unused)) const uint16_t station, const uint8_t subject, const uint8_t action, const uint8_t *const args, const uint8_t arglen,
                                                                                  __attribute__((unused)) const uint32_t now_ms, __attribute__((unused)) const char **const reason) {
    return iotdata_node_control_result_of(iotdata_node_diagnostics_control(subject, action, args, arglen));
}

#else /* !IOTDATA_NODE_DIAGNOSTICS -- compiled out, but every call site still type-checks */

static const uint8_t *const iotdata_node_diagnostics_control_actions = NULL;
#define IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTIONS_COUNT ((uint8_t)0)
/* Expands to NOTHING, so an app that splices this and the content module's pairs into one array
   still compiles with the recorder off -- and advertises only the other module's keys, which is
   exactly what a node with no recorder should say. */
#define IOTDATA_NODE_DIAGNOSTICS_CONTROL_ACTION_PAIRS
/* NULL, so a node with no recorder reports no diagnostics rather than an empty blackbox */
#define IOTDATA_NODE_DIAGNOSTICS_PULL    NULL
#define IOTDATA_NODE_DIAGNOSTICS_CONTROL NULL

static inline iotdata_node_diagnostics_emit_fn iotdata_node_diagnostics_emit_set(__attribute__((unused)) const iotdata_node_diagnostics_emit_fn fn) {
    return NULL;
}
static inline bool iotdata_node_diagnostics_ready(void) {
    return false;
}
static inline blackbox_handle_t *iotdata_node_diagnostics_handle(void) {
    return NULL;
}
static inline bool iotdata_node_diagnostics_begin(__attribute__((unused)) const uint8_t reason, __attribute__((unused)) const bool cold) {
    return false;
}
typedef struct {
    bool enabled;
    const char *persist_arg;
    blackbox_flush_t flush;
    uint32_t flush_ms;
    uint32_t max_records, max_bytes;
    uint8_t generations;
} iotdata_node_diagnostics_conf_t;
static inline bool iotdata_node_diagnostics_begin_conf(__attribute__((unused)) const iotdata_node_diagnostics_conf_t *const conf, __attribute__((unused)) const iotdata_node_bb_lc_event_t ev, __attribute__((unused)) const uint8_t reason) {
    return false;
}
static inline const char *iotdata_node_diagnostics_persist_arg(void) {
    return NULL;
}
static inline void iotdata_node_diagnostics_end(__attribute__((unused)) const iotdata_node_bb_lc_event_t ev, __attribute__((unused)) const uint8_t reason) {
}
static inline void iotdata_node_diagnostics_event(__attribute__((unused)) const iotdata_node_bb_lc_event_t ev, __attribute__((unused)) const uint8_t reason) {
}
static inline void iotdata_node_diagnostics_flush(void) {
}
static inline void iotdata_node_diagnostics_enable(__attribute__((unused)) const bool on) {
}
static inline void iotdata_node_diagnostics_clear(void) {
}
static inline void iotdata_node_diagnostics_bound(__attribute__((unused)) const uint32_t max_records, __attribute__((unused)) const uint32_t max_bytes) {
}
static inline size_t iotdata_node_diagnostics_pull(__attribute__((unused)) size_t *const cursor, __attribute__((unused)) uint32_t *const budget, __attribute__((unused)) char *const out, __attribute__((unused)) const size_t outsize) {
    return 0;
}
static inline void _iotdata_node_diagnostics_tick(__attribute__((unused)) const uint32_t now_ms) {
}
static inline void iotdata_node_diagnostics_stat(void) {
}
static inline void iotdata_node_diagnostics_dump_start(void) {
}
static inline bool iotdata_node_diagnostics_pump(void) {
    return false;
}
static inline void iotdata_node_diagnostics_tick(__attribute__((unused)) const uint32_t now_ms) {
}
static inline bool iotdata_node_diagnostics_control(__attribute__((unused)) const uint8_t subject, __attribute__((unused)) const uint8_t action, __attribute__((unused)) const uint8_t *const args,
                                                    __attribute__((unused)) const uint8_t arglen) {
    return false;
}
static inline iotdata_node_control_result_t iotdata_node_diagnostics_node_control(__attribute__((unused)) const uint16_t station, __attribute__((unused)) const uint8_t subject, __attribute__((unused)) const uint8_t action,
                                                                                  __attribute__((unused)) const uint8_t *const args, __attribute__((unused)) const uint8_t arglen, __attribute__((unused)) const uint32_t now_ms,
                                                                                  __attribute__((unused)) const char **const reason) {
    return IOTDATA_NODE_CONTROL_RESULT_UNKNOWN;
}

#endif /* IOTDATA_NODE_DIAGNOSTICS */

// -----------------------------------------------------------------------------------------------------------------------------------------
// ADAPTER IMPLEMENTATION
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_BLACKBOX_IMPLEMENTATION

static int iotdata_node_bb__enc_lifecycle(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_lifecycle_t *r = (const iotdata_node_bb_lifecycle_t *)data;
    return snprintf(out, n, "%u,%u", (unsigned)r->event, (unsigned)r->reason);
}
static int iotdata_node_bb__dec_lifecycle(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_lifecycle_t *r = (iotdata_node_bb_lifecycle_t *)data;
    unsigned e = 0, rs = 0;
    if (sscanf(in, "%u,%u", &e, &rs) != 2)
        return -1;
    r->event = (uint8_t)e;
    r->reason = (uint8_t)rs;
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_lifecycle = { "LC", iotdata_node_bb__enc_lifecycle, iotdata_node_bb__dec_lifecycle,
                                                                          true /* THE critical type: a lifecycle record explains a restart, and a staged one is lost by exactly the event it describes (I.12) */ };

/* THE FIELD WALKERS, SHARED BY EVERY ADDITION'S DECODER. Fields are positional and MAY BE EMPTY,
   which sscanf cannot express, so a decoder walks to a field and parses from there -- strtol stops
   at the comma of its own accord, and an empty field yields the caller's "unknown". `static inline`
   rather than `static` because an addition that needs none of them must not cost a
   -Wunused-function: with the power records gone from this file, the LC decoder needs none. */

static inline const char *iotdata_node_bb__field(const char *in, const int idx) {
    for (int i = 0; i < idx && in; i++)
        in = (in = strchr(in, ',')) ? in + 1 : NULL;
    return in;
}
static inline bool iotdata_node_bb__field_absent(const char *const f) {
    return !f || *f == '\0' || *f == ',' || *f == '\n';
}
static inline long iotdata_node_bb__field_num(const char *const in, const int idx, const long absent) {
    const char *const f = iotdata_node_bb__field(in, idx);
    return iotdata_node_bb__field_absent(f) ? absent : strtol(f, NULL, 10);
}
static inline void iotdata_node_bb__field_str(const char *const in, const int idx, char *const out, const size_t outlen, const bool to_end) {
    const char *const f = iotdata_node_bb__field(in, idx);
    out[0] = '\0';
    if (!iotdata_node_bb__field_absent(f)) {
        const char *end = to_end ? strchr(f, '\n') : strchr(f, ',');
        const size_t len = end ? (size_t)(end - f) : strlen(f);
        (void)snprintf(out, outlen, "%.*s", (int)(len < outlen - 1 ? len : outlen - 1), f);
    }
}

/* An absent numeric field is printed as nothing at all: ",,". */
#define _IOTDATA_NODE_BB_NUM(buf, val, absent) \
    do { \
        (buf)[0] = '\0'; \
        if ((val) != (absent)) \
            (void)snprintf((buf), sizeof(buf), "%ld", (long)(val)); \
    } while (0)

/*
 * A STATION, AND IT IS THE ONE FIELD IN A RECORD THAT IS NOT A NUMBER (I.13, finding 45).
 *
 * A station id is an IDENTIFIER. Nothing adds two of them, nothing compares one for magnitude, and
 * every other representation in this project spells it in three hex digits -- `%03" PRIX16` in
 * every log line, the MQTT topics, the lab config, the protocol, every console report. A record
 * that writes 0xF1B as `3867` is the only place that disagrees, and it cost the DIAGNOSTICS system
 * suite a false note on its first run: the assertion grepped for the hex, found nothing, and
 * reported that the recorded frames "may be other traffic on the bench" while the gateway's own
 * frame sat in the evidence file. A human reading a dump has the same problem and no test to catch
 * it.
 *
 * WHY THE `0x` IS THERE, when no log line has one: because a record is read by things that have no
 * schema. Bare `F1B` would need every reader to be told which columns are hex -- and `001` reads
 * identically in both bases, so getting it wrong is silent. The prefix makes the column
 * self-describing instead, with three consequences that are the whole reason for the choice:
 *   - `strtol(f, NULL, 0)` below reads the new spelling AND every record already in a store from
 *     before this change, so a store that spans a firmware upgrade stays correct rather than
 *     turning 3867 into 0x3867. Nothing has to be cleared, and no reader has to know the date.
 *   - csv2json's `Number("0xF1B")` is 3867 with no edit at all; the edit it did get only keeps the
 *     spelling in the JSON a person reads.
 *   - it is exactly the form `iotdata_node_control_station()` accepts, so a station copied out of a
 *     dump and pasted into a command reaches the node it was read from. That function's own
 *     comment is about the opposite case: `57d` typed back from a log parsed as decimal 57 and
 *     addressed somebody else without a word.
 * Octal is not a hazard: the prefix always precedes the digits, and no encoder here ever emitted a
 * leading zero.
 *
 * SEQUENCE, LEN AND THE REST STAY DECIMAL, and the line between them is not style: a sequence is
 * counted and compared, a length is measured, a result is an index into a names table. A station
 * is named. Only the named thing changes base.
 */
#define _IOTDATA_NODE_BB_STATION_FMT "0x%03X" /* and the argument is cast to (unsigned) */
#define _IOTDATA_NODE_BB_STATION(buf, val, absent) \
    do { \
        (buf)[0] = '\0'; \
        if ((val) != (absent)) \
            (void)snprintf((buf), sizeof(buf), _IOTDATA_NODE_BB_STATION_FMT, (unsigned)(val)); \
    } while (0)
static inline long iotdata_node_bb__field_station(const char *const in, const int idx, const long absent) {
    const char *const f = iotdata_node_bb__field(in, idx);
    return iotdata_node_bb__field_absent(f) ? absent : strtol(f, NULL, 0); /* 0, not 16: see above */
}

/*
 * THE RECORD CLOCK: "seq:up_ms", and ONE clock on every platform.
 *
 * `seq` is a counter in the reset-surviving domain, so records keep their order across a watchdog,
 * a panic and a deep sleep -- which also means it holds GARBAGE on a true cold start. A MAGIC WORD
 * is how that is detected, and NOT a reset-reason test: a USB-powered ESP32-C3 reports ESP_RST_USB
 * on a genuine power-up rather than ESP_RST_POWERON (the ROM logs it as rst:0x15
 * USB_UART_CHIP_RESET), so `if (reason == POWERON) seq = 0;` silently never fires and the garbage
 * survives every later reset. The magic word asks the only question that matters -- is this memory
 * ours -- and asks it the same way everywhere.
 *
 * RTC_NOINIT_ATTR IS THE PLATFORM'S: the real attribute on a device, nothing at all on a host. So
 * on a host these are ordinary statics -- zero at start, seeded by the same magic word, and the
 * counter restarts with the process, which is the truth, because a host restart IS a cold start.
 * A run is a run whether it began with a reset or with execve. `up_ms` is hw_time_ms() on both.
 *
 * A HOST THAT WANTS WALL CLOCK TIME IN ITS RECORDS says so for itself, with
 * BLACKBOX_CLOCK iotdata_node_blackbox_clock_wall below -- the application knows whether its
 * records will be read beside a syslog; this header does not.
 *
 * Both variables are owned HERE rather than by each app, so this cannot be got wrong per project.
 * Call iotdata_node_blackbox_begin() once before blackbox_init().
 */
#define IOTDATA_NODE_BLACKBOX_SEQ_MAGIC 0x1D5EC10Cu /* 'IDSEC-CLOC(k)' */

RTC_NOINIT_ATTR uint32_t iotdata_node_blackbox_seq;
RTC_NOINIT_ATTR static uint32_t iotdata_node_blackbox_seq_magic;

void iotdata_node_blackbox_begin(void) {
    if (iotdata_node_blackbox_seq_magic != IOTDATA_NODE_BLACKBOX_SEQ_MAGIC) { /* garbage: a cold start */
        iotdata_node_blackbox_seq = 0;
        iotdata_node_blackbox_seq_magic = IOTDATA_NODE_BLACKBOX_SEQ_MAGIC;
    }
}

int iotdata_node_blackbox_clock(char *out, size_t n) {
    return snprintf(out, n, "%u:%u", (unsigned)(++iotdata_node_blackbox_seq), (unsigned)hw_time_ms());
}

/* THE OTHER ONE, for a reader who needs to line records up against something outside this node.
   hw_clock() is the platform's wall clock and may be nothing but seconds since boot, so it is
   asked whether it means anything first -- a stamp that lies about a date is worse than a tick. */
int iotdata_node_blackbox_clock_wall(char *out, size_t n) {
    if (!hw_clock_is_set())
        return iotdata_node_blackbox_clock(out, n);
    return snprintf(out, n, "%lld", (long long)hw_clock() * 1000);
}

#endif /* IOTDATA_NODE_BLACKBOX_IMPLEMENTATION */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_DIAGNOSTICS_H */
