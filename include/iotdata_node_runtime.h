
#ifndef IOTDATA_NODE_RUNTIME_H
#define IOTDATA_NODE_RUNTIME_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_runtime.h - what a node IS and DOES, as against what it says. The library's
// iotdata_node.h defines the system TLVs -- the wire form every node speaks; this holds the running
// state behind them and the operations over it: identity and sequence, the receive window, building
// and sending the reports, and dispatching an arriving frame.
//
// EVERY ROLE USES THIS. A sensor, a simulator's virtual sensors, a relay and a gateway all keep an
// iotdata_node_t and drive it from here. relay_node.h and iotdata_gateway_node.h are built ON this,
// not instead of it -- they add what their role needs and leave the identity, the sequence rule and
// the window to the code below. (This header spent a while describing itself as the end-device
// counterpart to those two. It was not, and the name said platform, which it never was either.)
//
// WHAT THE WINDOW IS FOR is the end-device case, and it shapes the design even though the other
// roles do not sleep. A sensor is asleep almost always, so it cannot be commanded whenever a manager
// feels like it, because there is nothing listening. Instead it advertises: every
// IOTDATA_NODE_RECEIVE_EVERY_S it puts a RECEIVE TLV in its next outbound frame and then holds its
// receiver on for IOTDATA_NODE_RECEIVE_WINDOW_S. Whoever is holding a downstream frame for it --
// gateway or relay, see iotdata_node_down.h -- sends it in that window. An always-on role simply
// never closes its window, and the same code serves both.
//
// THE DEVICE DECIDES. Only it knows its power budget. A node that never advertises is never sent
// to, and that is the default, costing nothing. Everything above is the node choosing to be
// reachable, not something done to it.
//
// REQUIRES A DECODER on any node that accepts commands; one that only ever transmits could build
// with IOTDATA_NO_DECODE.
//
// SPLIT IN TWO, because a simulator is a fleet in one box: iotdata_node_params_t is per application (what
// the firmware is, how to transmit), iotdata_node_t is per station (identity, sequence, where its
// window has got to). A sensor has one node; a simulator has one per virtual sensor, each with its
// own window, so the simulated fleet behaves like a real one rather than all waking together.
//
// NO PERSISTENCE YET. The periods below are compile-time, and the window state lives whereever the
// caller puts iotdata_node_t -- RTC memory on a deep-sleeping sensor, plain RAM on a simulator. When
// config persistence arrives these become settable through CONFIG and this comment goes away.
//
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_RECEIVE_EVERY_S
#define IOTDATA_NODE_RECEIVE_EVERY_S (6u * 60u * 60u) /* 6 hours between windows */
#endif

/* The SAME number the protocol assumes of a RECEIVE that states no duration, by derivation through
   iotdata_node.h rather than by two copies agreeing: a node whose own window disagreed with what
   everyone else assumes of a silent one would be the odd case rather than the normal one. A manager
   can change it over the air -- it is a SETTINGS value -- so this is a default and not a limit. */
#ifndef IOTDATA_NODE_RECEIVE_WINDOW_S
#define IOTDATA_NODE_RECEIVE_WINDOW_S IOTDATA_NODE_RECEIVE_WINDOW_S_DEFAULT
#endif

/* The cadence cannot be derived the same way -- it is this header's and the settings default is
   declared before this file is read -- so it is asserted instead. A node WITH a settings block and
   one without must wake on the same schedule; they disagreed once, and the configured value turned
   out not to be the one anybody had read. Override one of these and the build says so. */
_Static_assert((unsigned)IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M * (unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S == (unsigned)IOTDATA_NODE_RECEIVE_EVERY_S,
               "IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M and IOTDATA_NODE_RECEIVE_EVERY_S must describe the same cadence");
/* AND THE UNIT ITSELF IS CHECKED, which is what makes it a constant rather than a comment: the two
   forms of "a period is minutes" must agree, or every cadence in the tree is wrong by 1000. */
_Static_assert((unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS == (unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S * 1000u, "a period's unit in ms and in s must be the same unit");

#ifndef IOTDATA_NODE_DIAG_RECORD_MAX
#define IOTDATA_NODE_DIAG_RECORD_MAX 128 /* one diagnostic record: only allocated when a device HAS a recorder */
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

/* The app adds its own STATUS keys -- battery, temperature, whatever it has. Called with the
   builder mid-flight, so it just appends. */
/* Fill in what is true of this device; iotdata_node_status_pack does the encoding. The app used to
   write keys into the payload itself, which is how three nodes came to emit three subsets of the
   same list in three orders. */
typedef void (*iotdata_node_status_fn)(uint16_t station, iotdata_node_status_t *out);
typedef bool (*iotdata_node_tx_fn)(const uint8_t *packet, size_t len);

/* A CONTROL key this layer does not know, offered to the application: already split into its
   subject and action, so the app never sees the CONTROL key or re-parses the prefix.
   Answers with one of the three in iotdata_node_control.h -- UNKNOWN (not mine, counted unknown
   and skipped rather than failing the frame), DONE, or REFUSED with an optional `*reason` for the
   console and the log. See WHAT HAPPENED TO IT there for why a bool was not enough. `reason` is
   never NULL; leaving it alone is fine. */
/* NOW_MS IS THE PASS'S CLOCK AND THE HANDLER MUST NOT READ ONE OF ITS OWN -- the same rule, for the
   same reason, as iotdata_node_console.h's dispatch. A module that stamps anything from a fresh
   reading stamps it LATER than the loop's own value, and every `now_ms - then_ms` in the tree is an
   unsigned subtraction: two milliseconds of the wrong sign is 4.29 billion the right one. The
   console learned that when `content insert` timed out in the pass that began it; the offers table
   would learn it as an advertisement that expired a second after it was made. */
typedef iotdata_node_control_result_t (*iotdata_node_control_fn)(uint16_t station, uint8_t subject, uint8_t action, const uint8_t *args, uint8_t arglen, uint32_t now_ms, const char **reason);

/* A CONTENT TLV addressed to this node -- an offer, today, since RANGES and CHUNKS do not exist
   yet. Takes the pass's clock for the reason above: an offer is stamped from it. */
typedef void (*iotdata_node_content_fn)(const uint8_t *val, uint8_t vlen, uint32_t now_ms);
/* The CONTENT inventory, which is the same module's answer in the other direction: the selection
   travels as the bytes it arrived as, `[scope][id:u24]*`, and the builder reads them (§15). */
typedef int (*iotdata_node_inventory_fn)(uint8_t *buf, size_t size, const uint8_t *sel, uint8_t sellen, iotdata_node_partial_t *p);

/* A STATUS TABLE this node keeps: how many rows, and one row at a time. Same pair the relay and the
   gateway have had all along -- an end device could not answer a table scope at all until the
   content store gave it one to answer, so a `stat content` to a sensor came back with the scalars
   and silence where the rows should have been.
 *
 * NO CLOCK, UNLIKE THE HANDLERS ABOVE, and the difference is real rather than an oversight: a row
   REPORTS elapsed time and never stamps anything, so a builder reading the clock a millisecond
   after the pass began makes an age a millisecond larger and nothing else. It is the stamping that
   must take the caller's value, because `now - stamp` is unsigned everywhere in this tree. */
typedef uint8_t (*iotdata_node_table_count_fn)(uint8_t entry);
typedef bool (*iotdata_node_table_row_fn)(uint8_t entry, uint8_t index, uint8_t *row);

/* One diagnostic record per call, from `cursor` (start it at 0), returning its length and 0 when
   there are no more -- the same shape the relay's node layer uses, so a device that gains a
   recorder plugs it in the same way wherever it runs. */
typedef size_t (*iotdata_node_diag_fn)(size_t *cursor, char *out, size_t outsize);

/* The device's own CONFIG. Reached through callbacks rather than by naming iotdata_node_config_table,
   because the table is compiled into the APPLICATION and this header is included before the X-macro
   that expands it -- the same reason the variant and control seams are function pointers.
   Build packs the table (resuming from `partial`); apply takes a record stream that arrived over the
   air and returns whether it committed, setting `reboot_out` when a written row demands one. */
typedef int (*iotdata_node_config_build_fn)(uint8_t *buf, size_t size, iotdata_node_partial_t *partial);
typedef bool (*iotdata_node_config_apply_fn)(const uint8_t *buf, size_t len, bool *reboot_out);

/* HOW A DUE REPORT GOES OUT, and the one seam the scheduler needs. The scheduler's job is WHEN; WHAT
   is the node layer's answer, and there are three node layers -- this header's own dispatch, the
   gateway's and the relay's -- each over its own state. A scheduler that named one of them could
   only ever schedule for one role, so it names none and is told.
   Returns whether a frame ACTUALLY WENT, because a refused frame must consume nothing. NULL means
   this header's own path, which is what an end device wants and costs it no call.
   (X1 makes the three dispatches one SHAPE. It does not make them one FUNCTION -- the state behind
   each stays its own layer's -- so this seam survives it.) */
/* NOW_MS IS THE PASS'S AND THE EMITTER MUST NOT READ ONE OF ITS OWN -- the same rule, for the same
   reason, as every other handler in this header. The relay's report path stamps its air pacing from
   it; the gateway's ignores it. */
typedef bool (*iotdata_node_schedule_report_fn)(void *ctx, uint8_t subject, uint8_t scope, uint32_t now_ms);

/* WHAT A NODE ANSWERS, one entry per reportable TLV type (X1).
 *
 * The three node layers used to answer "is this type answerable" with a switch each -- this
 * header's, the gateway's and the relay's -- and nothing compared them against the library's claim
 * in iotdata_node_tlv_is_reportable(). So RECEIVE and CONTENT were claimed reportable and answered
 * by none of them, on every node class at once, and no build or test could see it.
 *
 * The BUILDERS stay role-specific, because they must: a gateway's VARIANT packs none because it
 * produces no telemetry, and its STATUS carries mesh and peer tables a sensor has nothing to put
 * in. What stops being role-specific is the DISPATCH -- the mapping from a type to the builder for
 * it -- which is now one function over a table indexed BY THE TYPE ITSELF, so a type the library
 * calls reportable and the layer has no entry for is a hole with a name instead of silence.
 *
 * `ctx` is the node layer's own state, exactly as the emitter seam above takes it, and arrives the
 * same way: through iotdata_node_schedule_attach(). An empty answer is an answer, so an entry
 * returning 0 is correct and only a MISSING entry is a fault.
 *
 * THE SELECTION IS A BYTE STRING AND ITS MEANING IS THE SUBJECT'S -- `sel`/`sellen`, verbatim the
 * bytes a REQUEST carries after the subject byte. It replaced a lone `uint8_t scope`, and the
 * reason is that a scope byte cannot carry a selection: CONTENT is asked for one object by a u24
 * content-id, which does not fit in a byte and has nowhere else to travel. Carrying the string
 * instead costs nothing and ends an adaptation that was already being done by hand -- SETTINGS'
 * builder has always taken (sel, sellen), and the dispatch below used to synthesise a one-element
 * list from the scope byte to feed it.
 *
 * NO SELECTION MEANS EVERYTHING, which is why sellen 0 is not an error: it is the common case, and
 * it is what every caller not answering an explicit request passes.
 *
 * Each subject reads the string its own way, and the vocabularies are in TABLE 2 of iotdata_node.h:
 *
 *   STATUS    sel[0] = the group bitmask         CONFIG   sel[0] = ALL or WRITTEN
 *   VARIANT   sel[0] = the WANT bitmask          CONTENT  sel[0] = the scope, then u24 ids
 *   SETTINGS  a LIST of SETTINGS keys            VERSION / CONTROL / DIAGNOSTICS   ignored
 *
 * so a subject wanting only a scope reads iotdata_node_select_scope() and is done.
 */
typedef int (*iotdata_node_build_fn)(void *ctx, uint8_t *buf, size_t size, const uint8_t *sel, uint8_t sellen, iotdata_node_partial_t *partial);

/* The first selection byte, or 0 when nothing was selected -- which every subject whose selection
   is a single scope byte reads, and which keeps "absent" and "zero" the same answer on purpose:
   both mean "all of it", so a caller never has to decide which one it meant. */
static inline uint8_t iotdata_node_select_scope(const uint8_t *const sel, const uint8_t sellen) {
    return (sel != NULL && sellen > 0u) ? sel[0] : 0u;
}

typedef struct {
    /* What this instance HAS -- the rest of VERSION (chip, IDF, stamp, eFuse serial) is detected
       by iotdata_node_version.h and needs nothing from the app. May be NULL. */
    const iotdata_node_version_caps_t *caps;
    /* Fills iotdata_node_status_t. A plain end device leaves .mesh.present false -- it is in
       nobody's mesh and must OMIT the group rather than report a zeroed one. A node that both
       senses and relays, which is coming, fills the group in and answers the mesh scope as a
       relay does, without needing a second callback to do it. */
    iotdata_node_status_fn status;
    /* Optional, and filled by the CONTENT MODULE rather than by the app: the volume summary STATUS
       carries since the per-object table went (§15). A node with no content module leaves it NULL
       and omits the group, exactly as a node in nobody's mesh omits that one. It is its own
       callback and not part of `status` above because the app does not own these numbers -- the
       module that can see both the store and the offers does. */
    iotdata_node_status_content_fn status_content;
    iotdata_node_tx_fn tx;
    /* Optional: the same app-control seam the relay and the gateway have. `control_actions` is what
       it implements, so the CONTROL report can advertise it -- this layer cannot know, and a
       hardcoded list here would go stale the first time the app changed. */
    iotdata_node_control_fn control;
    /* The protocol's own settings, and where they persist. Both or neither: a settings block that
       cannot be flushed would answer a write with a promise rather than a fact. */
    iotdata_node_settings_t *settings;
    iotdata_node_state_t *state;
    /* The device's own configuration. BOTH OR NEITHER, for the settings pair's reason exactly: a
       table that can be read but not written would answer a write by ignoring it, and a table that
       can be written but not read could not answer with what is now true. A node with no config
       leaves both NULL and answers a CONFIG request with an empty report, which is an answer. */
    iotdata_node_config_build_fn config_build;
    iotdata_node_config_apply_fn config_apply;
    /* Optional: just the rows the last write named (iotdata_node_config_pack_written), which is what
       a write is answered with. Absent, the answer is the whole table, as it always was. */
    int (*config_build_written)(uint8_t *buf, size_t size);

    /* Optional: where a CONTENT TLV goes. A CALLBACK AND NOT A CALL INTO THE MODULE, even though
       the offers table happens to be visible from here by include order, because this header is
       also compiled on its own -- the host suite drives it with no content module in sight -- and
       because what a node does with an offer is the application's business. Absent, a CONTENT TLV
       is counted unknown, which is the truth for a node that keeps no offers. */
    iotdata_node_content_fn content;
    /* Optional: the other direction -- what this node HAS, when asked. A callback for the reason
       above, and the same seam the gateway's and the relay's own node layers install (§15): the
       content module is what can see both the store and the offers. Absent, a CONTENT request is
       answered EMPTILY, which is the truth for a node that holds nothing. */
    iotdata_node_inventory_fn content_inventory;
    /* Optional, and BOTH OR NEITHER: a count with no row builder would advertise rows nothing can
       produce, and a row builder with no count would never be asked for one. */
    iotdata_node_table_count_fn table_count;
    iotdata_node_table_row_fn table_row;

    const uint8_t *control_actions;
    uint8_t control_actions_count;
    /* Optional: a recorder. Most end devices have none, and then a diagnostics request is still
       ANSWERED -- see iotdata_node_build_diagnostics. */
    iotdata_node_diag_fn diag;
    /*
     * The receiver is NEVER off: a simulator on the bench, or any mains-powered end device.
     *
     * Such a node does not advertise at all, and the other two fields are ignored. A DOWN frame is
     * always TRANSMITTED first and only then held (see iotdata_node_down.h), so a node that is always
     * listening hears the immediate transmission -- the advertisement exists purely to tell a
     * holder when a SLEEPING node is briefly awake, and there is nothing to tell about a node that
     * never sleeps. The held copy simply goes unused and expires.
     *
     * The one thing given up is the retry path: if that immediate transmission is lost on the air,
     * nothing prompts the holder to try again, so the command has to be reissued. For a bench
     * instrument that is the right trade; a field node that wants the retry should advertise
     * occasionally instead, which is what receive_every_s is for.
     */
    bool receive_always;
    uint32_t receive_every_s;  /* 0 = never open a window: this node cannot be reached */
    uint16_t receive_window_s; /* advertised, so a sender can skip one too short to use */
    uint16_t packet_max;
} iotdata_node_params_t;

/* Per station. On a deep-sleeping sensor this must live in RTC memory to survive the sleep. */
typedef struct {
    uint16_t station;
    uint16_t sequence; /* our own, for frames we originate */
    /* Where `sequence` persists. NULL is fine and simply means it does not. The station id
       persists too, in the SETTINGS block -- see iotdata_node_settings_station(). */
    iotdata_node_state_t *state;
    uint32_t elapsed_ms;    /* since the last window closed */
    uint32_t window_end_ms; /* meaningful only while window_open */
    bool window_open;
    bool window_pending; /* due, and to be advertised in the next frame we send */
    uint32_t stat_rx, stat_requests, stat_reports, stat_commands, stat_unknown, stat_windows;
    /* Commands this node owns and declined on a nameable condition -- apart from both of the
       above, for the reason iotdata_node_control.h gives. `refusal` is the last one's words, for
       a console standing right here; it points at a literal and is never freed. */
    uint32_t stat_refused;
    const char *refusal;
    /* The config this node runs against, so that every iotdata_node_* call takes the NODE and nothing else.
       NOT persistent state, even though it lives in a struct that is: it points at function
       pointers and at the running state, so iotdata_node_attach() re-sets it on every boot and it is
       never trusted across one. */
    const iotdata_node_params_t *cfg;
    /* THE SCHEDULE'S RUNNING STATE, and it is VOLATILE on purpose. The rules themselves are policy
       and persist in the settings block; these stamps do not, because a reboot should restart the
       schedule and fire AT_STARTUP, which is what AT_STARTUP is for. One u32 per rule plus a
       pending bit, which at 16 subjects and 2 rules is 132 bytes against this struct's 3.6KB.
       Parallel to the report table rather than inside it, so the persisted image stays policy. */
    uint32_t sched_last_ms[IOTDATA_NODE_SETTINGS_REPORT_MAX][IOTDATA_NODE_SETTINGS_RULES_MAX];
    uint32_t sched_pending[(IOTDATA_NODE_SETTINGS_REPORT_MAX * IOTDATA_NODE_SETTINGS_RULES_MAX + 31u) / 32u];
    /* DOES sched_last_ms HOLD A REAL INSTANT FOR THIS RULE, which the stamp itself cannot say: a
       tick of 0 is a real time, so the sentinel is its own flag -- the rule
       iotdata_gateway_node.h kept its `period_primed` for. Read by ON_PERIOD, which owes its first
       report a phase, and by the change floor, which has nothing to serve a floor from until the
       rule has been serviced at all. */
    uint32_t sched_stamped[(IOTDATA_NODE_SETTINGS_REPORT_MAX * IOTDATA_NODE_SETTINGS_RULES_MAX + 31u) / 32u];
    uint32_t sched_next_ms;  /* the ONE deadline a tick compares against */
    uint32_t sched_begin_ms; /* when the schedule started, for the startup backoff */
    /* THE SCHEDULER'S OWN CLOCK, and it is not the platform's. A sleepy node is the reason: this
       struct lives in RTC memory and survives deep sleep, while esp_timer -- what hw_time_ms()
       reads -- RESTARTS at zero on every wake. Stamps taken against that clock would read as being
       in the far future after the first sleep, every span would underflow, and the node would
       re-run its entire schedule on every wake for ever.
       So the clock below only ever moves FORWARD: a tick adds however much the platform clock has
       advanced since it was last shown one, and a span the platform clock will NOT show -- a deep
       sleep -- is added by iotdata_node_schedule_elapsed(). A clock going backwards is read as the
       platform's having restarted and adds nothing, because the sleep that caused it was already
       accounted for before the node went down. */
    uint32_t sched_clock_ms;
    uint32_t sched_seen_ms;
    bool sched_clock_begun;
    bool sched_idle;         /* nothing is scheduled at all: do not wake for it */
    bool sched_begun;
    /* CONSECUTIVE REFUSALS, PER RULE. Per rule and not per node, because one subject's refusals must
       not abandon another subject's owed report -- and because an unbuildable subject would
       otherwise ask its builder on every pass for ever. See THE GIVE-UP in the tick. */
    uint8_t sched_tries[IOTDATA_NODE_SETTINGS_REPORT_MAX][IOTDATA_NODE_SETTINGS_RULES_MAX];
    /* THE STATUS MODULE'S OWN STORAGE, and it is here because `build_status` has nowhere else: the
       last persistence health this node reported, so a CHANGE in it can be noticed. The module
       contract's first obligation -- store WHAT changed -- for the one status fact that is a
       threshold rather than a running number. See iotdata_node_status_persist_tick(). */
    uint8_t status_persist_last;
    bool status_persist_known;
    uint32_t sched_jitter_ms; /* THIS node's offset within the startup window: see schedule_begin */
    /* WHOSE RULES, AND WHOSE EMITTER. Both NULL on an end device, which then schedules its own
       settings through its own dispatch and needs no call to say so. A node layer that keeps its
       settings and its builders elsewhere -- the gateway does both -- says so once with
       iotdata_node_schedule_attach(). */
    const iotdata_node_settings_t *sched_settings;
    iotdata_node_schedule_report_fn sched_report;
    /* ITS BUILDERS, indexed by TLV type (X1): NULL means this header's own table, which is what an
       end device wants. A layer that supplies one is answered from it for every type, so the table
       it passes must cover every reportable type -- see iotdata_node_build(). */
    const iotdata_node_build_fn *sched_build;
    void *sched_ctx;
    /* REPORTS THAT DID NOT GO, which until X2 was the one thing a dropped report never recorded:
       a builder that refused, or an encode that would not fit, returned false to a caller that had
       nothing to say about it. A node under-reporting with no trace is the same complaint H1 and H2
       make, so it gets a number. (No log line here: a platform header returns facts and the caller
       picks the level -- see iotdata_platform_seam.) */
    uint16_t stat_reports_failed;
    iotdata_encoder_t _encoder;
    iotdata_decoder_t _decoder;
    uint8_t _packet[IOTDATA_MAX_PACKET_SIZE];
    uint8_t _kvbuf[IOTDATA_TLV_VALUE_MAX];
} iotdata_node_t;

// -----------------------------------------------------------------------------------------------------------------------------------------

/* REQUIRED, ON EVERY BOOT, before anything else touches the node. Separate from bind() because the
   two are not equally optional -- `state` may be NULL and an unpersisted node still works, whereas
   a node with no config cannot answer a request, build a report or decide a window. Separate from
   init() because init runs only on a COLD boot: the struct lives in RTC memory and survives deep
   sleep, so a sleeping node would otherwise keep the pointer the PREVIOUS boot left, which reads
   as correct right up until the binary underneath it changes. */
static inline void iotdata_node_attach(iotdata_node_t *const n, const iotdata_node_params_t *const cfg) {
    n->cfg = cfg;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline const iotdata_node_params_t *iotdata_node_params(const iotdata_node_t *const n) {
    return n->cfg;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint16_t iotdata_node_window_s(const iotdata_node_t *const n) {
    const iotdata_node_params_t *const cfg = n->cfg;
    return cfg->settings ? iotdata_node_settings_window_s(cfg->settings) : cfg->receive_window_s;
}

static inline uint32_t iotdata_node_window_every_s(const iotdata_node_t *const n) {
    const iotdata_node_params_t *const cfg = n->cfg;
    return cfg->settings ? iotdata_node_settings_interval_s(cfg->settings) : cfg->receive_every_s;
}

static inline uint32_t iotdata_node_window_ms(const iotdata_node_t *const n) {
    return (uint32_t)iotdata_node_window_s(n) * 1000u; /* u16 seconds is 18.2h at the top, nowhere near a wrap */
}

/* Saturating, where the window above cannot overflow at all: the settings interval is capped at a
   week, but cfg->receive_every_s is whatever the application put there and a uint32 of milliseconds
   runs out at 49.7 days. A cadence that long and one of 0xFFFFFFFF ms are the same answer in the
   field; what matters is that an absurd one cannot wrap round into a frantic one. 0 is still 0,
   and still means never. */
static inline uint32_t iotdata_node_window_every_ms(const iotdata_node_t *const n) {
    const uint32_t every_s = iotdata_node_window_every_s(n);
    return (every_s > 0xFFFFFFFFu / 1000u) ? 0xFFFFFFFFu : every_s * 1000u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHAT A REPORT'S VALUE MAY ACTUALLY HOLD, and the reason this is a function rather than a
 * sizeof() at each call site (X2).
 *
 * A report is one TLV in one packet. Every paging builder used to be handed the PACKET budget as if
 * it were the VALUE budget -- 256 where the room is 246 -- and a builder that filled what it was
 * given produced a value the encoder then refused, silently: the relay's DIAGNOSTICS answered
 * nothing at all whenever its recorder was non-empty, which is every state except the one the
 * tests left it in. Worse, a kv block of exactly 256 is not even refused: every reader of one takes
 * its length as a uint8_t, so 256 arrives as 0 and the report reads EMPTY.
 *
 * MEASURED against the encoder, with one presence byte: 246 encodes for a lone TLV and 247 is
 * refused by iotdata_encode_tlv(); 243 encodes with a PARTIAL riding along and 244 is refused by
 * iotdata_encode_end(). This returns 246 and 240 -- three short of each measured ceiling, because
 * IOTDATA_TLV_VALUE_MAX reserves the worst-case presence width rather than the one byte a
 * field-free report actually spends. That is deliberate: three bytes on a 240-byte page costs
 * nothing, and the number stays correct if a report ever carries a field.
 *
 * A PARTIAL TLV costs its own header plus its value, which is the 6 bytes the bench measured.
 */
#define IOTDATA_NODE_PARTIAL_TLV_BYTES ((size_t)IOTDATA_TLV_HEADER_BYTES + (size_t)IOTDATA_NODE_PARTIAL_SIZE)

/* IT TAKES THE PACKET SIZE AND NOT THE NODE, which is not a stylistic choice: a node layer of its
   own -- the gateway's, the relay's -- never calls iotdata_node_attach(), so `n->cfg` is NULL on
   its iotdata_node_t and anything reading a budget through it would fault. More than that, the
   caller must pass THE SAME number it then hands iotdata_encode_begin(), or this computes room in
   a packet of one size for a buffer of another, which is the X2 bug moved rather than fixed. */
static inline size_t iotdata_node_value_room(const size_t packet, const bool paging) {
    /* the same subtraction IOTDATA_TLV_VALUE_BUDGET makes, against the packet actually in hand */
    const size_t fixed = ((size_t)IOTDATA_HEADER_BITS + 7u) / 8u + (size_t)IOTDATA_PRES_MAXIMUM + (size_t)IOTDATA_TLV_HEADER_BYTES + (paging ? IOTDATA_NODE_PARTIAL_TLV_BYTES : 0u);
    const size_t room = (packet > fixed) ? packet - fixed : 0u;
    return room < (size_t)IOTDATA_TLV_LENGTH_MAX ? room : (size_t)IOTDATA_TLV_LENGTH_MAX;
}

static inline size_t iotdata_node_packet_budget(const iotdata_node_t *const n) {
    const iotdata_node_params_t *const cfg = n->cfg;
    const size_t want = (cfg->packet_max != 0u) ? (size_t)cfg->packet_max : (size_t)IOTDATA_MAX_PACKET_SIZE;
    return want < (size_t)IOTDATA_MAX_PACKET_SIZE ? want : (size_t)IOTDATA_MAX_PACKET_SIZE;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * ONE STATION, ONE SEQUENCE, and this is where it lives.
 *
 * (station, sequence) is the protocol's whole identity for a packet, so a station that both relays
 * and reports still has a SINGLE stream: two counters under one id give a receiver two interleaved
 * sequences, and then dedup can drop a good frame because the other stream already used that
 * number, while counting gaps to measure loss becomes meaningless. Every module that emits a frame
 * as us takes a pointer to this and none keeps a counter of its own.
 *
 * `state` may be NULL -- an unpersisted node still counts, it just starts from 0 after a reboot.
 */
/* Registration, split out from init because the two happen at DIFFERENT times on a sleeping node.
   The struct lives in RTC memory and must survive a deep sleep, so init -- which memsets -- runs
   only on a cold boot; but the store has to be told about the block on EVERY boot or it has
   nothing to flush or load. An always-on node calls init alone and never notices the difference. */
static inline bool iotdata_node_bind(iotdata_node_t *const n, iotdata_node_state_t *const state, const uint32_t tag) {
    n->state = state;
    return iotdata_node_state_insert(state, tag, 1u, &n->sequence, sizeof(n->sequence), NULL);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_init(iotdata_node_t *const n, const uint16_t station, iotdata_node_state_t *const state, const uint32_t tag) {
    *n = (iotdata_node_t){ .station = station };
    (void)iotdata_node_bind(n, state, tag);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint16_t iotdata_node_station(const iotdata_node_t *const n) {
    return n->station;
}

static inline bool iotdata_node_station_restore(iotdata_node_t *const n, const iotdata_node_settings_t *const s) {
    if (!n || !s)
        return false;
    const uint16_t station = iotdata_node_settings_station(s);
    if (station == n->station || station == 0u || station >= IOTDATA_STATION_MAX)
        return false;
    n->station = station;
    return true;
}

static inline bool iotdata_node_station_adopt(iotdata_node_t *const n, const uint16_t station) {
    if (!n || station == n->station || station == 0u || station >= IOTDATA_STATION_MAX)
        return false;
    n->station = station;
    n->sequence = 0;
    if (n->state)
        (void)iotdata_node_state_flush(n->state);
    return true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint16_t iotdata_node_sequence(const iotdata_node_t *const n) {
    return n->sequence;
}

static inline void iotdata_node_sequence_used(iotdata_node_t *const n) {
    n->sequence = iotdata_sequence_next(n->sequence);
    iotdata_node_state_touch(n->state);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Account for time passing. Returns true when a window has become due, at which point the next
   frame this node sends should carry a RECEIVE TLV. */
static inline bool iotdata_node_window_advance(iotdata_node_t *const n, const uint32_t delta_ms) {
    const iotdata_node_params_t *const cfg = n->cfg;
    if (cfg->receive_always)
        return false;
    const uint32_t every_ms = iotdata_node_window_every_ms(n);
    if (every_ms == 0)
        return false;
    if (n->window_pending)
        return true; /* already due and not yet advertised */
    n->elapsed_ms += delta_ms;
    if (n->elapsed_ms < every_ms)
        return false;
    n->window_pending = true;
    return true;
}

static inline bool iotdata_node_window_pending(const iotdata_node_t *const n) {
    return n->window_pending;
}

static inline void iotdata_node_window_begin(iotdata_node_t *const n, const uint32_t now_ms) {
    n->window_pending = false;
    n->window_open = true;
    n->window_end_ms = now_ms + iotdata_node_window_ms(n);
    n->elapsed_ms = 0;
    n->stat_windows++;
}

static inline bool iotdata_node_window_active(const iotdata_node_t *const n, const uint32_t now_ms) {
    const iotdata_node_params_t *const cfg = n->cfg;
    return cfg->receive_always || (n->window_open && (int32_t)(n->window_end_ms - now_ms) > 0);
}

static inline void iotdata_node_window_end(iotdata_node_t *const n) {
    n->window_open = false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// Builders. Same contract as the relay and gateway: the length, or -1 if it could not be built.
// Length 0 is a valid answer, so callers test for -1 and never for 0.
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_add_str(iotdata_kvr_t *const kv, const uint8_t key, const char *const s) {
    if (s && *s != '\0')
        iotdata_kvr_add_str(kv, key, s);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_receive_append(const iotdata_node_t *const n, iotdata_encoder_t *const enc) {
    const iotdata_node_params_t *const cfg = n->cfg;
    uint8_t kv[16]; /* duration 4 + types 6 + delay 6: all three fit, so the advert cannot truncate */
    /* 0 = unstated = "listening, for anything", which is the whole truth for an always-on node.
     *
     * NO DELAY EITHER, and that is a decision rather than an omission: this node advertises when its
     * window is open or about to be, so the countdown is zero. A node that wanted to state a future
     * window -- transmit at noon, listen in the evening -- would pass it here, but it must not until
     * the holder side acts on it (iotdata_node_down.h holds such a window rather than serving it). */
    /* THE KIND MASK COMES FROM THE RULE, which is what makes it manageable: a node advertises what
       its own RECEIVE rule says its windows are for, so narrowing one is a SETTINGS write over the
       air rather than a firmware change (U2). 0 -- every node's default -- states nothing and costs
       no bytes.
       THE DELAY IS STILL 0, AND THAT IS THE RECORDED STATE rather than an omission: letting an
       application state one is the producer half of a FUTURE IMPLEMENTATION (NOTES_NODE §3.1), and
       it is not worth having without the holder half -- a stated delay is held until the next snoop
       rather than woken for, so it would cost a delivery instead of earning one. A node that wants
       to state one passes it to iotdata_node_receive_build() directly, which already takes it. */
    const size_t kvlen = iotdata_node_receive_build(kv, sizeof(kv), cfg->receive_always ? 0u : iotdata_node_window_s(n), 0u,
                                                    (cfg->settings != NULL) ? iotdata_node_settings_kinds(cfg->settings) : (uint16_t)IOTDATA_CONTENT_KINDS_ANY, 0u);
    return iotdata_encode_tlv(enc, IOTDATA_NODE_TLV_RECEIVE, kv, (uint8_t)kvlen) == IOTDATA_OK;
}

static inline bool iotdata_node_receive_announce(iotdata_node_t *const n) {
    const iotdata_node_params_t *const cfg = n->cfg;
    if (!cfg->tx)
        return false;
    size_t len = 0;
    if (iotdata_encode_begin(&n->_encoder, n->_packet, iotdata_node_packet_budget(n), 0, n->station, n->sequence) != IOTDATA_OK)
        return false;
    if (!iotdata_node_receive_append(n, &n->_encoder))
        return false;
    if (iotdata_encode_end(&n->_encoder, &len) != IOTDATA_OK)
        return false;
    iotdata_node_sequence_used(n);
    return cfg->tx(n->_packet, len);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_version(const iotdata_node_t *const n, uint8_t *const buf, const size_t size) {
    const iotdata_node_params_t *const cfg = n->cfg;
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    return iotdata_node_version_pack(&kv, &(const iotdata_node_version_t){ .caps = cfg->caps });
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_variant(uint8_t *const buf, const size_t size, const uint8_t want, iotdata_node_partial_t *const p) {
    return iotdata_node_variant_pack(buf, size, want, p);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * THE SCALARS, THEN THE ROWS, and it is the relay's node_build_status() algorithm deliberately --
 * one report shape for every role, so a manager reading a sensor's answer and a relay's is reading
 * the same thing. Paged through `partial` for the same reason the other builders are: a table can
 * outgrow one frame, and a report that quietly stopped would be a node under-reporting what it
 * holds with nothing to say so.
 *
 * COUNTS BEFORE THE APP'S CALLBACK, so an application can override one it knows better. `has_image`
 * after it, because that is the firmware layer's answer and not the app's to give.
 *
 * NOTHING IS CLAIMED ABOUT THE TABLES AN END DEVICE DOES NOT KEEP. A relay sets has_stations and
 * has_filters unconditionally, because "I have heard nobody" is worth reporting from a node whose
 * job is hearing people; a sensor has neither table, so it says nothing about them rather than
 * reporting two zeroes forever. `content` IS claimed whenever the node has the table at all, count
 * zero included -- a manager asking whether an offer landed wants "no" rather than silence.
 */
/* THE STORE'S HEALTH AS THE PROTOCOL STATES IT, and it lives here rather than in
   iotdata_node_state.h on that header's own instruction: state is "read and written by the firmware
   ONLY ... no names, no validators, no adapters and no wire format -- it is native bytes", so a
   mapping onto a STATUS enum is exactly what does not belong in it. (It was written there first and
   the build said so: several translation units include the state module without the protocol.) This
   header already holds both halves, which makes it the seam.

   FILLED HERE AND NOT BY THE APPLICATION, for the same reason the image is: this layer holds the
   store pointer and an app would only be copying a fact out of it. A node with no store answers
   NONE, which is an answer rather than a silence. */
static inline bool _iotdata_node_persist_status(const iotdata_node_state_t *const st, uint8_t *const out) {
    if (out == NULL)
        return false;
    *out = (st == NULL || st->ds == NULL) ? (uint8_t)IOTDATA_NODE_STATUS_PERSIST_NONE
           : !iotdata_node_state_fits(st) ? (uint8_t)IOTDATA_NODE_STATUS_PERSIST_OVERSIZE
           : (st->stat_failed > 0u)       ? (uint8_t)IOTDATA_NODE_STATUS_PERSIST_FAILING
                                          : (uint8_t)IOTDATA_NODE_STATUS_PERSIST_OK;
    return true;
}

static inline int iotdata_node_build_status(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t scope, iotdata_node_partial_t *const p) {
    const iotdata_node_params_t *const cfg = n->cfg;
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    const uint32_t cursor = (p != NULL) ? p->cursor : 0u;
    uint8_t ti = (uint8_t)(cursor >> 16), ri = (uint8_t)(cursor & 0xFFFFu);
    uint8_t packed = 0;
    bool more = false;
    if (cursor == 0u) {
        iotdata_node_status_t s = { 0 };
        if (cfg->status)
            cfg->status(n->station, &s); /* the app knows its own uptime, battery, heap */
        /* THE CONTENT VOLUME, from the module rather than from the app, and after it for the reason
           the persistence health is after it: this layer holds the pointer and the app would only
           be copying facts back out of it (§15). */
        if (cfg->status_content)
            cfg->status_content(&s.content);
        s.has_image = iotdata_node_firmware_image_status(&s.image);
        s.has_persist = _iotdata_node_persist_status(cfg->state, &s.persist);
        if (iotdata_node_status_pack(&kv, &s, scope) < 0)
            return -1;
    }
    if (cfg->table_count != NULL && cfg->table_row != NULL)
        while (ti < IOTDATA_NODE_STATUS_TABLE_COUNT && !more) {
            const iotdata_node_status_table_t *const t = &iotdata_node_status_tables[ti];
            if ((scope & t->scope) != 0) {
                const uint8_t count = cfg->table_count(t->entry);
                for (; ri < count; ri++) {
                    if (kv.len + 2u + (size_t)t->width > size) {
                        more = true;
                        break;
                    }
                    uint8_t row[IOTDATA_NODE_STATUS_ENTRY_MAX] = { 0 };
                    if (cfg->table_row(t->entry, ri, row)) {
                        iotdata_kvr_add(&kv, t->entry, row, t->width);
                        packed++;
                    }
                }
            }
            /* ADVANCED ONLY WHEN A TABLE FINISHED, which is why this is not the loop's own
               increment any more: an increment runs when the inner loop BREAKS as well as when it
               completes, so a page that stopped mid-table had `ri` reset to 0 under it and the
               cursor said "this table, first row" every single time. The report then re-sent its
               first page for as long as the caller kept asking. Nothing caught it because every
               table in this tree happens to fit one frame -- it was the CONTENT table, spanning a
               store and a set of offers, that did not, and that table has since become a summary
               (§15). The fix stays, and so does the note: the next table to outgrow a frame would
               walk into this again, and the tables that are left are tables of stations. */
            if (!more) {
                ti++;
                ri = 0;
            }
        }
    if (p != NULL) {
        p->chunk = packed;
        p->more = more;
        p->cursor = more ? (uint32_t)(((uint32_t)ti << 16) | ri) : 0u; /* ti is still the table that did not finish */
    }
    return kv.overflow ? -1 : (int)kv.len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* CONFIG's scope, as STATUS has one: 0 is the whole table -- what a request is answered with -- and
   WRITTEN is the rows a write named, which is what the write is answered with. */
/* the scope constants are the PROTOCOL's: see IOTDATA_NODE_CONFIG_SCOPE_* in iotdata_node.h */

static inline int iotdata_node_build_config(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t scope, iotdata_node_partial_t *const partial) {
    const iotdata_node_params_t *const cfg = n->cfg;
    if (scope == IOTDATA_NODE_CONFIG_SCOPE_WRITTEN && cfg->config_build_written)
        return cfg->config_build_written(buf, size);
    if (cfg->config_build)
        return cfg->config_build(buf, size, partial);
    return 0;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_control(const iotdata_node_t *const n, uint8_t *const buf, const size_t size) {
    const iotdata_node_params_t *const cfg = n->cfg;
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    /* an end device keeps no mesh tables */
    return iotdata_node_control_pack(&kv, &(const iotdata_node_control_report_t){ .actions = cfg->control_actions, .actions_count = cfg->control_actions_count });
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_diagnostics(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, iotdata_node_partial_t *const p) {
    const iotdata_node_params_t *const cfg = n->cfg;
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    uint8_t packed = 0;
    bool more = false;
    if (cfg->diag) {
        static char rec[IOTDATA_NODE_DIAG_RECORD_MAX]; // XXX
        size_t cursor = 0, reclen;
        iotdata_kvr_add_u8(&kv, IOTDATA_NODE_DIAGNOSTICS_TYPE, IOTDATA_NODE_DIAG_BLACKBOX);
        while ((reclen = cfg->diag(&cursor, rec, sizeof(rec))) > 0) {
            if (reclen > 255u || kv.len + 2u + reclen > size) {
                more = true; /* what does not fit waits for the next request */
                break;
            }
            iotdata_kvr_add(&kv, IOTDATA_NODE_DIAGNOSTICS_DATA, rec, (uint8_t)reclen);
            packed++;
        }
    }
    if (p) {
        p->chunk = packed;
        p->more = more;
        p->total = (uint8_t)(p->index + packed + (more ? 1u : 0u));
    }
    return kv.overflow ? -1 : (int)kv.len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_settings(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen) {
    const iotdata_node_params_t *const cfg = n->cfg;
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    if (cfg->settings)
        return iotdata_node_settings_pack(&kv, cfg->settings, sel, sellen);
    return kv.overflow ? -1 : (int)kv.len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* RECEIVE IS THE ONE DELIBERATE HOLE, and finding out why is most of what X1 bought.
 *
 * It looks like a three-line entry: iotdata_node_receive_build() has always packed the advert, and
 * node-tlvs.md said as much ("RECEIVE's builder already exists and becomes an entry"). Wiring it
 * made the relay stop reporting STATUS on its period, which is how the real shape turned up --
 * iotdata_node_settings.h says it plainly: "RECEIVE's rule IS the window: its period is how often
 * the window opens, its scope is how long it stays open". The record in the rules table is a
 * WINDOW SPECIFICATION that iotdata_node_settings_window_s() and _interval_s() read as config. It
 * is not a request to emit anything, and its default period is the same six hours as STATUS's --
 * so a builder turns every node's window spec into a periodic report that also takes the one frame
 * a tick that STATUS wanted.
 *
 * So answering a REQUEST for RECEIVE and firing RECEIVE's rule are two different changes, and only
 * the first is wanted. That is H1, with the scheduler side it turns out to need, and it belongs to
 * RECEIVE's own walk step beside the accepted-types question (E2/U2) rather than being smuggled in
 * here. Until then the hole has a NAME: iotdata_node_build_missing() returns exactly RECEIVE, the
 * tests assert exactly RECEIVE, and a tenth reportable type cannot arrive unnoticed. */

/* CONTENT: THE INVENTORY, and an EMPTY ANSWER when no module is installed -- empty being a real
   answer rather than a placeholder, which this header says for CONFIG ("answers a CONFIG request
   with an empty report, which is an answer"), for DIAGNOSTICS ("a diagnostics request is still
   ANSWERED") and for VARIANT ("an empty VARIANT is a report, not a failure to answer"). So a node
   that holds nothing says so, instead of the silence a manager cannot tell apart from a node that
   is gone.
   NOT A KVR WHEN THERE IS ONE, because CONTENT is the one system TLV that never was: the module
   returns packed positional bytes. The kvr below is only the empty case, where 0 bytes is 0 bytes
   either way.
   WIRED 2026-11-25 with §15's step 4, and it had to be: this layer's STATUS now reports the VOLUME
   of what a node holds, so leaving the inventory a stub would have had one subject describing
   content that the subject whose job it is denied having. */
static inline int iotdata_node_build_content(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen,
                                             iotdata_node_partial_t *const partial) {
    if (n->cfg->content_inventory != NULL)
        return n->cfg->content_inventory(buf, size, sel, sellen, partial);
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    return kv.overflow ? -1 : (int)kv.len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE ONE DISPATCH (X1). One mapping from a type to the builder for it, indexed by the type, for
 * every node layer -- this header's own table below, or the layer's own when it attached one.
 *
 * It is ONE FUNCTION and the tables are not one table, which is the distinction the emitter seam
 * above already draws: the state behind each layer stays its own layer's, so a sensor never
 * compiles the gateway's answers. What they no longer get to disagree about is WHICH TYPES EXIST.
 *
 * A type the library calls reportable and the table has no entry for returns -1 -- the same as an
 * unreportable type, but for the opposite reason, and the two are worth telling apart: use
 * iotdata_node_build_missing() to find the holes. A COMPLETE table is the right shape because an
 * empty answer is an answer, so there is no reportable type a node legitimately cannot answer.
 */
static inline iotdata_node_build_fn iotdata_node_build_entry(const iotdata_node_t *const n, const uint8_t type) {
    if (!iotdata_node_tlv_is_reportable(type) || type >= (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT)
        return NULL;
    return (n->sched_build != NULL) ? n->sched_build[type] : NULL;
}

/* Every reportable type this node cannot answer, as a bitmask over the type numbers. 0 is a
   complete table, which is what every layer owes; anything else names a hole, and a test asserting
   this is what stops a tenth reportable type being added with nowhere to land. */
static inline uint16_t iotdata_node_build_missing(const iotdata_node_t *const n);

static inline int iotdata_node_build(const iotdata_node_t *const n, const uint8_t type, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen,
                                     iotdata_node_partial_t *const partial) {
    if (!iotdata_node_tlv_is_reportable(type))
        return -1;
    if (n->sched_build != NULL) {
        const iotdata_node_build_fn fn = (type < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT) ? n->sched_build[type] : NULL;
        return (fn != NULL) ? fn(n->sched_ctx, buf, size, sel, sellen, partial) : -1;
    }
    /* NEITHER A LAYER'S TABLE NOR THIS HEADER'S PARAMETERS, which is a node nothing can answer for:
       the builders below all read iotdata_node_params_t, and a node layer of its own never attaches
       one (its parameters live in its own state). Refusing beats faulting -- and it is worth saying
       that this is the shape of a MISSING iotdata_node_build_attach(), not of a node with nothing
       to report. */
    if (n->cfg == NULL)
        return -1;
    const uint8_t scope = iotdata_node_select_scope(sel, sellen);
    switch (type) {
    /* IOTDATA_NODE_TLV_RECEIVE: the deliberate hole -- see above */
    case IOTDATA_NODE_TLV_VERSION:
        return iotdata_node_build_version(n, buf, size);
    case IOTDATA_NODE_TLV_VARIANT:
        return iotdata_node_build_variant(buf, size, scope, partial);
    case IOTDATA_NODE_TLV_STATUS:
        return iotdata_node_build_status(n, buf, size, scope, partial);
    case IOTDATA_NODE_TLV_CONFIG:
        return iotdata_node_build_config(n, buf, size, scope, partial);
    case IOTDATA_NODE_TLV_CONTROL:
        return iotdata_node_build_control(n, buf, size);
    case IOTDATA_NODE_TLV_DIAGNOSTICS:
        return iotdata_node_build_diagnostics(n, buf, size, partial);
    case IOTDATA_NODE_TLV_CONTENT:
        return iotdata_node_build_content(n, buf, size, sel, sellen, partial);
    case IOTDATA_NODE_TLV_SETTINGS:
        /* STRAIGHT THROUGH, because SETTINGS' selection was always a LIST of keys rather than a
           scope -- this is the hand adaptation the seam change removed. */
        return iotdata_node_build_settings(n, buf, size, sel, sellen);
    default:
        return -1; /* unreachable while the table above covers the reportable set */
    }
}

/* Defined after the dispatch because it asks it the question: for a layer with its own table the
   entry is the answer, and for this header's own the switch above is exhaustive by construction,
   so only an attached table can have holes. */
static inline uint16_t iotdata_node_build_missing(const iotdata_node_t *const n) {
    uint16_t missing = 0;
    if (n->sched_build == NULL)
        return 0;
    for (uint8_t t = 0; t < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT; t++)
        if (iotdata_node_tlv_is_reportable(t) && iotdata_node_build_entry(n, t) == NULL)
            missing = (uint16_t)(missing | (uint16_t)(1u << t));
    return missing;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Reply with one system TLV, as an ordinary frame from us. A report says who SENT it, so there is
   no addressing to do -- whoever is listening republishes it. */
/* `sel`/`sellen` are the SUBJECT's selection, as the build seam above defines them; an empty
   selection is "all of it", which is what every caller that is not answering an explicit request
   passes. iotdata_node_report_scoped() is the one-scope-byte convenience over this. */
/* One chunk of a report. `partial` NULL is the old behaviour exactly; non-NULL carries the walk
   across calls and comes back with `more` set while records remain.
 *
 * The CALLER decides when to send the next one. Looping in here would put a whole report on the
 * air back-to-back, and at 2.4kbps against a 180ms inter-frame floor that is a node colliding with
 * itself -- so a paged report goes out on the application's own transmit cadence, one chunk a
 * cycle. */
static inline bool iotdata_node_report_paged(iotdata_node_t *const n, const uint8_t type, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const partial) {
    const iotdata_node_params_t *const cfg = n->cfg;
    if (!cfg->tx)
        return false;
    iotdata_node_partial_begin(partial, n->sequence);
    /* THE VALUE ROOM, not the packet budget (X2) -- and `partial != NULL` is the test for whether a
       PARTIAL may ride along, decided BEFORE the builder runs because the builder needs the number.
       A report handed a partial it then does not need spends 6 bytes it could have used, which is
       the right way round: the other way round is a report that cannot be encoded. */
    const size_t budget = iotdata_node_packet_budget(n);
    const size_t room = iotdata_node_value_room(budget, partial != NULL);
    const int kvlen = iotdata_node_build(n, type, n->_kvbuf, room < sizeof(n->_kvbuf) ? room : sizeof(n->_kvbuf), sel, sellen, partial);
    if (kvlen < 0) {
        n->stat_reports_failed++;
        return false;
    }
    size_t len = 0;
    if (iotdata_encode_begin(&n->_encoder, n->_packet, budget, 0, n->station, n->sequence) != IOTDATA_OK) {
        n->stat_reports_failed++;
        return false;
    }
    if (iotdata_node_partial_needed(partial) && !iotdata_node_partial_emit(&n->_encoder, partial)) {
        n->stat_reports_failed++;
        return false;
    }
    if (iotdata_encode_tlv(&n->_encoder, type, n->_kvbuf, (uint8_t)kvlen) != IOTDATA_OK) {
        n->stat_reports_failed++;
        return false;
    }
    if (iotdata_encode_end(&n->_encoder, &len) != IOTDATA_OK) {
        n->stat_reports_failed++;
        return false;
    }
    n->stat_reports++;
    if (cfg->tx(n->_packet, len)) {
        iotdata_node_sequence_used(n);      /* only now: the rule is that a refused frame consumes nothing */
        iotdata_node_partial_sent(partial); /* only now: a refused frame must not skip its records */
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* One chunk, with a selection: the rest needs a caller that loops. */
static inline bool iotdata_node_report_select(iotdata_node_t *const n, const uint8_t type, const uint8_t *const sel, const uint8_t sellen) {
    return iotdata_node_report_paged(n, type, sel, sellen, &(iotdata_node_partial_t){ 0 });
}

/* The same, for the subjects whose selection is one scope byte. 0 stays "all of it" and travels as
   NO selection, which is the same answer by the seam's own rule. */
static inline bool iotdata_node_report_scoped(iotdata_node_t *const n, const uint8_t type, const uint8_t scope) {
    return iotdata_node_report_select(n, type, (scope != 0u) ? &scope : NULL, (scope != 0u) ? 1u : 0u);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_report(iotdata_node_t *const n, const uint8_t type) {
    return iotdata_node_report_scoped(n, type, 0); /* 0 = every group */
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_process_config(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, bool *const reboot_out) {
    const iotdata_node_params_t *const cfg = n->cfg;
    n->stat_commands++;
    if (cfg->config_apply)
        (void)cfg->config_apply(kv, kvlen, reboot_out);
    (void)iotdata_node_report_scoped(n, IOTDATA_NODE_TLV_CONFIG, IOTDATA_NODE_CONFIG_SCOPE_WRITTEN); /* what it named, not the table */
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_process_control(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, const uint32_t now_ms, bool *const reboot_out) {
    const iotdata_node_params_t *const cfg = n->cfg;
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(kv, kvlen, &cur, &key, &val, &vlen)) {
        /* REQUEST: [subject][selection...]. A subject that is a TLV type is answered by a report of
           that type, and THE SELECTION GOES THROUGH VERBATIM -- it used to be read here, as one
           byte, for STATUS alone, which is why no other subject could be asked a narrowed question
           over the air. What the bytes mean is the subject's, so this layer does not look at them:
           an empty tail is "all of it" and a subject that has no vocabulary ignores whatever came. */
        if (key == IOTDATA_NODE_CONTROL_REQUEST && vlen >= 1) {
            const uint8_t subject = val[0];
            /* counted a request only once it is one we can answer: NODE and MESH have nothing to
               report, and a subject we do not implement is unknown rather than serviced */
            if (iotdata_node_tlv_is_reportable(subject)) {
                n->stat_requests++;
                (void)iotdata_node_report_select(n, subject, (vlen > 1u) ? val + 1 : NULL, (uint8_t)(vlen - 1u));
            } else
                n->stat_unknown++;
        } else if (key == IOTDATA_NODE_CONTROL_CONTROL && vlen >= 2) { /* CONTROL: [subject][action][args...] */
            const uint8_t subject = val[0], action = val[1];
            const uint8_t *const args = (vlen > 2) ? val + 2 : NULL, arglen = (uint8_t)(vlen - 2);
            if (subject == IOTDATA_NODE_SUBJECT_NODE && action == IOTDATA_NODE_ACTION_NODE_REBOOT) {
                n->stat_commands++;
                if (reboot_out)
                    *reboot_out = true;
            } else if (subject == IOTDATA_NODE_SUBJECT_NODE && action == IOTDATA_NODE_ACTION_NODE_ROLLBACK) {
                if (iotdata_node_firmware_rollback_possible())
                    (void)iotdata_node_firmware_rollback(); /* does not return when it works */
                n->stat_refused++;
                n->refusal = "no fallback image to roll back to";
            } else {
                /* not ours: offer it to the app before giving up. A mesh command reaching a node with
                no mesh lands here and is correctly counted unknown. */
                const char *reason = NULL;
                switch (cfg->control ? cfg->control(n->station, subject, action, args, arglen, now_ms, &reason) : IOTDATA_NODE_CONTROL_RESULT_UNKNOWN) {
                case IOTDATA_NODE_CONTROL_RESULT_DONE:
                    n->stat_commands++;
                    break;
                case IOTDATA_NODE_CONTROL_RESULT_REFUSED:
                    n->stat_refused++;
                    n->refusal = reason ? reason : "refused, without saying why";
                    break;
                default:
                    n->stat_unknown++; /* skipped, not fatal: an older node meeting a newer manager */
                    break;
                }
            }
        } else
            n->stat_unknown++; /* a proprietary key, or one from a newer manager: skipped, not fatal */
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_process_settings(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, __attribute__((unused)) bool *const reboot_out) {
    const iotdata_node_params_t *const cfg = n->cfg;
    n->stat_commands++;
    if (cfg->settings && iotdata_node_settings_apply(cfg->settings, kv, kvlen)) {
        (void)iotdata_node_settings_commit(cfg->settings, cfg->state);
        (void)iotdata_node_station_adopt(n, iotdata_node_settings_station(cfg->settings));
    }
    (void)iotdata_node_report_scoped(n, IOTDATA_NODE_TLV_SETTINGS, 0);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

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

/* THE CONTINUOUS CLOCK, derived from whatever the caller's platform clock says. Mutating on
   purpose: every entry point passes its now_ms through here first, and a second call in the same
   pass adds nothing, so the conversion costs one subtraction wherever it happens. */
static inline uint32_t _iotdata_node_sched_now(iotdata_node_t *const n, const uint32_t now_ms) {
    if (!n->sched_clock_begun) {
        n->sched_clock_begun = true;
        n->sched_seen_ms = now_ms;
        return n->sched_clock_ms;
    }
    const uint32_t d = now_ms - n->sched_seen_ms; /* unsigned, so a 49-day wrap is still a span */
    n->sched_seen_ms = now_ms;
    if (d <= 0x7FFFFFFFu)
        n->sched_clock_ms += d;
    /* else: backwards. The platform clock restarted under us -- which on an ESP32 is what a deep
       sleep does to esp_timer -- and the sleep itself was added before we went down. */
    return n->sched_clock_ms;
}

/* A SPAN THE PLATFORM CLOCK WILL NOT SHOW: a deep sleep, told to the schedule before it happens,
   exactly as iotdata_node_window_advance() is told the same cycle. An always-on node never calls
   this and its clock is simply the platform's, offset. */
static inline void iotdata_node_schedule_elapsed(iotdata_node_t *const n, const uint32_t ms) {
    if (n != NULL)
        n->sched_clock_ms += ms;
}

/* WHOSE RULES. The attached set if there is one, else the node's own through its params -- live, not
   latched at begin(), so a settings block that is restored from flash after the node is built is
   still the one the schedule walks. */
static inline const iotdata_node_settings_t *_iotdata_node_sched_settings(const iotdata_node_t *const n) {
    return n->sched_settings ? n->sched_settings : (n->cfg ? n->cfg->settings : NULL);
}

/* WHOSE EMITTER. See iotdata_node_schedule_report_fn. */
static inline bool _iotdata_node_sched_emit(iotdata_node_t *const n, const uint8_t subject, const uint8_t scope, const uint32_t now_ms) {
    return n->sched_report ? n->sched_report(n->sched_ctx, subject, scope, now_ms) : iotdata_node_report_scoped(n, subject, scope);
}

/* Say whose rules and whose emitter, for a node layer that is not this header's. Call it before
   iotdata_node_schedule_begin(); an end device calls it never. */
static inline void iotdata_node_schedule_attach(iotdata_node_t *const n, const iotdata_node_settings_t *const settings, const iotdata_node_schedule_report_fn report, void *const ctx) {
    n->sched_settings = settings;
    n->sched_report = report;
    n->sched_ctx = ctx;
}

/* SAY WHOSE BUILDERS, which is a SEPARATE call from the one above on purpose (X1).
 *
 * The rules and the emitter cannot be known until there are settings to read, so the layers attach
 * those late -- the relay from node_settings_attach(), which "most callers pass NULL". The builders
 * are known the moment the layer exists, and the difference matters: a layer that had its own
 * builders but had not attached yet would otherwise be answered from THIS header's table instead,
 * silently, which is a worse failure than the one X1 set out to remove. So this is called from the
 * layer's begin(), where it cannot be skipped.
 *
 * `build` must cover every type iotdata_node_tlv_is_reportable() admits; iotdata_node_build_missing()
 * is the assertion, and an entry that answers emptily is a complete entry. */
static inline void iotdata_node_build_attach(iotdata_node_t *const n, const iotdata_node_build_fn *const build, void *const ctx) {
    n->sched_build = build;
    n->sched_ctx = ctx;
}

static inline uint8_t _iotdata_node_sched_slot(const uint8_t ri, const uint8_t j) {
    return (uint8_t)(ri * (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX + j);
}
static inline bool _iotdata_node_sched_pending(const iotdata_node_t *const n, const uint8_t slot) {
    return ((n->sched_pending[slot / 32u] >> (slot % 32u)) & 1u) != 0u;
}
static inline void _iotdata_node_sched_pend(iotdata_node_t *const n, const uint8_t slot, const bool on) {
    if (on)
        n->sched_pending[slot / 32u] |= (uint32_t)1u << (slot % 32u);
    else
        n->sched_pending[slot / 32u] &= ~((uint32_t)1u << (slot % 32u));
}
static inline bool _iotdata_node_sched_stamped(const iotdata_node_t *const n, const uint8_t slot) {
    return ((n->sched_stamped[slot / 32u] >> (slot % 32u)) & 1u) != 0u;
}

/* WHEN THIS RULE IS NEXT DUE, as a delay from now. 0 means now; UINT32_MAX means never, which is a
   real answer -- a rule with no pending notification is not waiting for anything. */
static inline uint32_t _iotdata_node_sched_due_in(const iotdata_node_t *const n, const uint8_t ri, const uint8_t j, const iotdata_node_settings_rule_t *const r, const uint32_t now_ms) {
    const uint8_t slot = _iotdata_node_sched_slot(ri, j);
    const uint32_t since = now_ms - n->sched_last_ms[ri][j]; /* unsigned, so a tick wrap is still a span */
    switch (r->trigger) {
    case IOTDATA_NODE_TRIGGER_AT_STARTUP: {
        if (!_iotdata_node_sched_pending(n, slot))
            return UINT32_MAX; /* sent, and it is once */
        const uint32_t waited = now_ms - n->sched_begin_ms;
        return (waited >= n->sched_jitter_ms) ? 0u : (n->sched_jitter_ms - waited);
    }
    case IOTDATA_NODE_TRIGGER_ON_PERIOD: {
        if (r->period_m == 0u)
            return UINT32_MAX; /* a rule with no cadence says never, and never is a value */
        /* THE FIRST ONE CARRIES THE PHASE, and every one after it inherits it for free, because a
           firing stamps the instant it actually went. */
        const uint32_t every = (uint32_t)r->period_m * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS + (_iotdata_node_sched_stamped(n, slot) ? 0u : n->sched_jitter_ms);
        return (since >= every) ? 0u : (every - since);
    }
    case IOTDATA_NODE_TRIGGER_ON_CHANGE:
    case IOTDATA_NODE_TRIGGER_ON_EVENT: {
        if (!_iotdata_node_sched_pending(n, slot))
            return UINT32_MAX; /* nothing has happened: not waiting, not late */
        if (!_iotdata_node_sched_stamped(n, slot))
            return 0u; /* never emitted, so there is no floor to serve */
        const uint32_t floor_ms = (uint32_t)r->period_m * (uint32_t)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS;
        return (since >= floor_ms) ? 0u : (floor_ms - since);
    }
    default:
        return UINT32_MAX; /* a trigger from a newer manager: not ours to schedule */
    }
}

/* The ONE deadline, recomputed after anything that could move it. This is what makes a tick a single
   comparison instead of a walk of every rule on every pass -- which is nothing on an ESP32 and
   measurable on the AVR target this library still builds for. */
static inline void _iotdata_node_sched_rearm(iotdata_node_t *const n, const uint32_t now_ms) {
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    uint32_t soonest = UINT32_MAX;
    if (set != NULL)
        for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++)
            for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; j++) {
                const iotdata_node_settings_rule_t *const r = &set->report[ri].rule[j];
                if (r->trigger == IOTDATA_NODE_TRIGGER_NONE)
                    break;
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
    return (window != 0u) ? ((entropy ^ ((uint32_t)station * 2654435761u)) % window) : 0u;
}

static inline void iotdata_node_schedule_begin(iotdata_node_t *const n, const uint32_t platform_now_ms, const uint32_t entropy) {
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    n->sched_begin_ms = now_ms;
    n->sched_begun = true;
    n->sched_jitter_ms = iotdata_node_schedule_offset_ms(n->station, entropy);
    for (size_t i = 0; i < sizeof(n->sched_pending) / sizeof(n->sched_pending[0]); i++)
        n->sched_pending[i] = n->sched_stamped[i] = 0u;
    if (set != NULL)
        for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++)
            for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; j++) {
                n->sched_last_ms[ri][j] = now_ms;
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
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    if (_iotdata_node_sched_settings(n) == NULL || !n->sched_begun || n->sched_idle)
        return false;
    return (uint32_t)(now_ms - n->sched_next_ms) <= 0x7FFFFFFFu;
}

/* WHERE THIS NODE SITS in the startup window, for a test that must know and a console that wants to
   say why nothing has gone out yet. */
static inline uint32_t iotdata_node_schedule_jitter_ms(const iotdata_node_t *const n) {
    return n->sched_jitter_ms;
}

/* WOULD ANY RULE USE A CLASSIFICATION? Asked by a module before it pays to derive one -- which on a
   sleepy node can mean reading a filename off flash. A module that does not care simply notifies
   with 0, which matches every rule. */
static inline bool iotdata_node_schedule_wants(const iotdata_node_t *const n, const uint8_t subject, const uint8_t trigger) {
    return iotdata_node_settings_rule_of(_iotdata_node_sched_settings(n), subject, trigger) != NULL;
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
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    if (set == NULL || mask == 0u)
        return;
    for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++) {
        const uint8_t subject = set->report[ri].subject;
        if (subject >= 31u || ((mask >> subject) & 1u) == 0u)
            continue;
        for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; j++) {
            const uint8_t slot = _iotdata_node_sched_slot(ri, j);
            n->sched_last_ms[ri][j] = now_ms;
            n->sched_tries[ri][j] = 0;
            n->sched_stamped[slot / 32u] &= ~((uint32_t)1u << (slot % 32u));
            _iotdata_node_sched_pend(n, slot, false);
        }
    }
    _iotdata_node_sched_rearm(n, now_ms);
}

/* THE MODULE'S ONE CALL. `specific` is what the occurrence was, as a number this layer never
   interprets: 0 in a RULE means "any", so a module with nothing to classify passes 0 and matches.
   Takes the PASS's clock and must not read one of its own -- every `now - then` here is an unsigned
   subtraction, and two milliseconds of the wrong sign is 4.29 billion the right one. */
static inline void _iotdata_node_sched_notify(iotdata_node_t *const n, const uint8_t subject, const uint16_t specific, const uint32_t platform_now_ms, const uint8_t trigger) {
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    if (set == NULL)
        return;
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX; ri++) {
        if (set->report[ri].subject != subject)
            continue;
        for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; j++) {
            const iotdata_node_settings_rule_t *const r = &set->report[ri].rule[j];
            if (r->trigger == IOTDATA_NODE_TRIGGER_NONE)
                break;
            /* THE WHOLE MATCH, and it knows nothing: 0 is any, otherwise the bits have to overlap */
            if (r->trigger == trigger && (r->specific == 0u || (r->specific & specific) != 0u))
                _iotdata_node_sched_pend(n, _iotdata_node_sched_slot(ri, j), true);
        }
        break;
    }
    _iotdata_node_sched_rearm(n, now_ms);
}

static inline void iotdata_node_schedule_changed(iotdata_node_t *const n, const uint8_t subject, const uint16_t specific, const uint32_t now_ms) {
    _iotdata_node_sched_notify(n, subject, specific, now_ms, IOTDATA_NODE_TRIGGER_ON_CHANGE);
}

static inline void iotdata_node_schedule_event(iotdata_node_t *const n, const uint8_t subject, const uint16_t specific, const uint32_t now_ms) {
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
    uint8_t now = 0;
    if (n == NULL || !_iotdata_node_persist_status(state, &now))
        return;
    if (!n->status_persist_known) {
        n->status_persist_known = true;
        n->status_persist_last = now;
        return;
    }
    if (now == n->status_persist_last)
        return;
    n->status_persist_last = now;
    /* SCOPED TO THE GROUP THE FACT LIVES IN, so the report that follows is the node's scalars and
       not every table it keeps -- which on a gateway is a great deal of frame for one byte that
       moved. The rule's own scope wins when it fires; this is what the notification is ABOUT. */
    iotdata_node_schedule_changed(n, IOTDATA_NODE_TLV_STATUS, (uint16_t)IOTDATA_NODE_STATUS_SPECIFIC_PERSIST, now_ms);
}

/* ONE DUE REPORT, OR NONE. Returns true if a frame went. Call it every pass: the common case is one
   unsigned comparison and a return. */
static inline bool iotdata_node_schedule_tick(iotdata_node_t *const n, const uint32_t platform_now_ms) {
    const iotdata_node_settings_t *const set = _iotdata_node_sched_settings(n);
    /* CONVERTED EVEN WHEN THERE IS NOTHING TO DO, so the clock keeps up with the platform's on a
       node whose schedule is empty and then is not -- a rule written over the air must not find a
       clock that stopped advancing an hour ago. */
    const uint32_t now_ms = _iotdata_node_sched_now(n, platform_now_ms);
    if (set == NULL || !n->sched_begun || n->sched_idle)
        return false;
    if ((uint32_t)(now_ms - n->sched_next_ms) > 0x7FFFFFFFu)
        return false; /* not yet. An unsigned compare that survives the tick wrap. */

    bool sent = false;
    for (uint8_t ri = 0; ri < set->report_count && ri < (uint8_t)IOTDATA_NODE_SETTINGS_REPORT_MAX && !sent; ri++)
        for (uint8_t j = 0; j < (uint8_t)IOTDATA_NODE_SETTINGS_RULES_MAX; j++) {
            const iotdata_node_settings_rule_t *const r = &set->report[ri].rule[j];
            if (r->trigger == IOTDATA_NODE_TRIGGER_NONE)
                break;
            if (_iotdata_node_sched_due_in(n, ri, j, r, now_ms) != 0u)
                continue;
            const uint8_t slot = _iotdata_node_sched_slot(ri, j);
            /* THE BUILDER DOES THE REST, and it is the subject's own -- this layer hands over a
               scope and asks. The dispatch CAN carry a selection now, so `specific` is no longer
               blocked on plumbing; what it is blocked on is a per-subject answer to how a rule's
               two u16 fields project onto a selection string, and that is not uniform. Projecting
               them blindly would break SETTINGS, whose selection is a LIST OF KEYS: a rule with
               scope 0 and specific 0 would arrive as three zero bytes and read as "the station
               three times", silently dropping the rules from every scheduled settings report. So
               the scope byte alone goes through, exactly as before, until each subject says what
               its rule should select. */
            /* AND ONE SUBJECT'S SCOPE MUST NOT GO THROUGH AT ALL, which is E3's finding sitting in
               live code: a scope byte is a SELECTOR, and RECEIVE's scope is a window LENGTH in
               seconds -- so a 300-second window truncates to 44 and would be read as a selector.
               Nothing has read it yet because RECEIVE has no builder (H1), which is exactly why it
               is worth closing now rather than when H1 walks into it: this passes NOTHING for that
               subject instead of something wrong, and RECEIVE's producer reads the length from
               iotdata_node_settings_window_s(), where the name carries the unit. */
            const uint8_t select = (set->report[ri].subject == (uint8_t)IOTDATA_NODE_TLV_RECEIVE) ? 0u : (uint8_t)r->scope;
            if (_iotdata_node_sched_emit(n, set->report[ri].subject, select, now_ms)) {
                n->sched_last_ms[ri][j] = now_ms;
                n->sched_stamped[slot / 32u] |= (uint32_t)1u << (slot % 32u);
                n->sched_tries[ri][j] = 0;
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
             * for its trigger without this code having to know which it is looking at. */
            if (++n->sched_tries[ri][j] >= (uint8_t)IOTDATA_NODE_SCHEDULE_TRIES) {
                n->sched_tries[ri][j] = 0;
                n->sched_last_ms[ri][j] = now_ms;
                n->sched_stamped[slot / 32u] |= (uint32_t)1u << (slot % 32u);
                _iotdata_node_sched_pend(n, slot, false);
            }
        }

    _iotdata_node_sched_rearm(n, now_ms);
    return sent;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* A frame arrived while our window was open. Returns true if it was a downstream CONTROL for us and we acted on it. */
static inline bool iotdata_node_on_frame(iotdata_node_t *const n, const uint8_t *const buf, const size_t len, const uint32_t now_ms, bool *const reboot_out) {
    if (len < IOTDATA_MIN_PACKET_SIZE)
        return false;

    const uint8_t variant = (uint8_t)((buf[0] >> 4) & 0x0F);
    const uint16_t station = (uint16_t)(((uint16_t)(buf[0] & 0x0F) << 8) | buf[1]);
    const uint16_t sequence = (uint16_t)(((uint16_t)buf[2] << 8) | buf[3]);

    if (variant == IOTDATA_VARIANT_MESH || !iotdata_node_is_down(sequence))
        return false;
    if (!iotdata_node_addressed_to(station, n->station))
        return false;
    if (iotdata_decode(buf, len, &n->_decoder) != IOTDATA_OK || n->_decoder.tlv_count == 0)
        return false;
    n->stat_rx++;

    bool acted = false;
    for (uint8_t i = 0; i < n->_decoder.tlv_count; i++) {
        const iotdata_decoder_tlv_t *const t = &n->_decoder.tlv[i];
        if (t->format == IOTDATA_TLV_FMT_RAW && t->type == IOTDATA_NODE_TLV_CONFIG) {
            iotdata_node_process_config(n, t->raw, t->length, reboot_out);
            acted = true;
        } else if (t->format == IOTDATA_TLV_FMT_RAW && t->type == IOTDATA_NODE_TLV_CONTROL) {
            iotdata_node_process_control(n, t->raw, t->length, now_ms, reboot_out);
            acted = true;
        } else if (t->format == IOTDATA_TLV_FMT_RAW && t->type == IOTDATA_NODE_TLV_SETTINGS) {
            iotdata_node_process_settings(n, t->raw, t->length, reboot_out);
            acted = true;
        } else if (t->format == IOTDATA_TLV_FMT_RAW && t->type == IOTDATA_NODE_TLV_CONTENT && n->cfg->content != NULL) {
            /* NOT COUNTED AS A COMMAND, because nothing was asked of this node: it has been TOLD
               what some content IS, and whether it ever wants the bytes is its own decision, taken
               later and on its own power budget. */
            n->cfg->content(t->raw, t->length, now_ms);
            acted = true;
        } else
            n->stat_unknown++;
    }
    return acted;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_RUNTIME_H */
