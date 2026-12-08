#ifndef IOTDATA_NODE_DIAGNOSTICS_POWER_H
#define IOTDATA_NODE_DIAGNOSTICS_POWER_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_diagnostics_power.h - the POWER records: what is supplying this node, and what that
// supply is doing.
//
// AN ADDITION, and the first one to be split out (2026-12-03). iotdata_node_diagnostics.h is the
// CORE: the recorder, the clock, the pool, the console and control words, and the ONE record every
// node shares -- a lifecycle event. Everything else a node might record is a file like this one:
// its record types, its encoders and decoders, its struct configs, and the two call layers (one
// against any handle, one against the singleton), including the compiled-out stubs so a call site
// needs no #if. Nothing here knows about the recorder's internals beyond the two statics the core
// owns, and the core knows nothing about this.
//
// WHY SPLIT IT. Three records of eleven, sixty enum values and a hundred lines of codec for a
// subject most nodes do not have: the power story belongs to nodes that run on a battery or a
// panel, and the gateway and the relay record none of it. The core was 984 lines and two thirds of
// it was one subject's.
//
// INCLUDE AFTER iotdata_node_diagnostics.h, and define IOTDATA_NODE_BLACKBOX_IMPLEMENTATION the
// same way: the implementation at the foot of this file uses the core's field helpers, which are
// in the core's own implementation block.
//
// AND THE GENERIC PRODUCER IS HERE TOO, at the foot of the file: the two-rail story every
// stored-energy node tells, taking the board's numbers as DATA. It used to be a file of its own
// that read the battery driver and the board's pins directly, which is what kept it out of the
// mandatory set and out of every test. What is left in an application is the six lines that fill
// in its struct from whatever driver that board has.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* -------- power: what is supplying this node, and what that supply is doing -------------------
 *
 * A node has RAILS, not "a power supply": a panel feeds a charger feeds a pack feeds a regulator
 * feeds the device, and each is a separate thing with separate facts. Every record below carries a
 * rail index, and PWS carries from_rail, so the log describes the actual graph rather than one
 * anonymous supply. Three records, by how often they have anything new to say:
 *
 *   PWS  what a rail IS, and how it is measured. Once per boot, and on change.
 *   PWD  one source-specific fact as key=value. The escape hatch: BMS topology today, per-cell
 *        voltages tomorrow, vendor detail forever -- no schema change, no length ceiling. A key
 *        that turns out permanent and load-bearing graduates to a field in PWS or PW.
 *   PWE  what a rail is DOING. The frequent one, and the event says why the line exists.
 *
 * Two kinds of rail, and the distinction decides which fields mean anything: a STORAGE source has
 * a volume (capacity_mah, pct), a FLOW source has only a rate (limit_mw, and pct is meaningless).
 * A REGULATED rail is neither -- it is an output, and what is interesting is what feeds it.
 *
 * Absent fields are EMPTY in the encoded line, not zero. A recorder that cannot say "not measured"
 * invites a reader to believe a zero, and most of these fields are unmeasurable on most hardware.
 * Initialise with IOTDATA_NODE_BB_POWER_EVENT_INIT / _SOURCE_INIT so a struct never claims 0V by omission. */

#define IOTDATA_NODE_BB_PW_NO_I32  INT32_MIN
#define IOTDATA_NODE_BB_PW_NO_U32  0u /* a capacity or a rating of zero is not a fact */
#define IOTDATA_NODE_BB_PW_NO_PCT  0xFFu
#define IOTDATA_NODE_BB_PW_NO_DEGC INT8_MIN
#define IOTDATA_NODE_BB_PW_NO_RAIL 0xFFu /* and, in from_rail, "nothing feeds this: it is a root" */

typedef enum {
    IOTDATA_NODE_BB_PW_SAMPLE = 0,    /* a periodic reading (emitted on change, see the note below) */
    IOTDATA_NODE_BB_PW_BOOT,          /* the first reading of this session                         */
    IOTDATA_NODE_BB_PW_LOW,           /* crossed into low                                          */
    IOTDATA_NODE_BB_PW_CRITICAL,      /* crossed into critical                                     */
    IOTDATA_NODE_BB_PW_MINIMUM,       /* a new lowest reading ever seen on this rail               */
    IOTDATA_NODE_BB_PW_BROWNOUT_PRE,  /* the last reading BEFORE a brownout: where the floor IS     */
    IOTDATA_NODE_BB_PW_CHARGE_START,  /* began taking charge                                       */
    IOTDATA_NODE_BB_PW_CHARGE_STOP,   /* stopped                                                   */
    IOTDATA_NODE_BB_PW_SOURCE_CHANGE, /* a rail appeared, vanished, or was swapped                 */
    IOTDATA_NODE_BB_PW_FAULT,         /* the source, or the measurement of it, is faulty           */
} iotdata_node_bb_pw_event_t;

typedef enum {
    IOTDATA_NODE_BB_PW_TYPE_UNKNOWN = 0,
    IOTDATA_NODE_BB_PW_TYPE_BATTERY,   /* storage */
    IOTDATA_NODE_BB_PW_TYPE_SUPERCAP,  /* storage */
    IOTDATA_NODE_BB_PW_TYPE_SOLAR,     /* flow    */
    IOTDATA_NODE_BB_PW_TYPE_MAINS,     /* flow    */
    IOTDATA_NODE_BB_PW_TYPE_USB,       /* flow    */
    IOTDATA_NODE_BB_PW_TYPE_POE,       /* flow    */
    IOTDATA_NODE_BB_PW_TYPE_GENERATOR, /* flow    */
    IOTDATA_NODE_BB_PW_TYPE_REGULATED, /* neither: an output rail, fed by from_rail */
} iotdata_node_bb_pw_type_t;

#define IOTDATA_NODE_BB_PW_FORM_DC 0
#define IOTDATA_NODE_BB_PW_FORM_AC 1

/* Chemistry of a storage rail. Its own numbering, with 0 = "not a chemistry": a caller maps its
   own battery type onto this rather than assuming the two agree. */
typedef enum {
    IOTDATA_NODE_BB_PW_CHEM_NONE = 0,
    IOTDATA_NODE_BB_PW_CHEM_LIION,
    IOTDATA_NODE_BB_PW_CHEM_LIPO,
    IOTDATA_NODE_BB_PW_CHEM_LIFEPO4,
    IOTDATA_NODE_BB_PW_CHEM_NIMH,
    IOTDATA_NODE_BB_PW_CHEM_LEAD,
    IOTDATA_NODE_BB_PW_CHEM_ALKALINE,
} iotdata_node_bb_pw_chem_t;

#define IOTDATA_NODE_BB_PW_FLAG_PRESENT     (1U << 0) /* a source is actually attached                */
#define IOTDATA_NODE_BB_PW_FLAG_CHARGING    (1U << 1)
#define IOTDATA_NODE_BB_PW_FLAG_DISCHARGING (1U << 2)
#define IOTDATA_NODE_BB_PW_FLAG_EXTERNAL    (1U << 3) /* running on something other than the storage  */
#define IOTDATA_NODE_BB_PW_FLAG_LOW         (1U << 4)
#define IOTDATA_NODE_BB_PW_FLAG_CRITICAL    (1U << 5)
#define IOTDATA_NODE_BB_PW_FLAG_LIMITED     (1U << 6) /* at the source's RATING, not at its capacity  */
#define IOTDATA_NODE_BB_PW_FLAG_FAULT       (1U << 7)

// @blackbox tag=PWE
typedef struct {
    uint8_t event; /* iotdata_node_bb_pw_event_t                                                     */
    uint8_t rail;
    int32_t mv; /* signed, and wide: negative rails exist and 230V mains is 230000              */
    int32_t ua; /* signed: + flowing INTO the load, - INTO the source (charging). uA to 2147A   */
    int32_t mw; /* signed, same convention. Kept although V*I: on AC it is NOT derivable        */
    uint8_t pct;
    int8_t degc;   /* the SOURCE's temperature: its capacity and impedance both move with it    */
    uint8_t flags; /* IOTDATA_NODE_BB_PW_FLAG_*                                                      */
} iotdata_node_bb_power_event_t;

// @blackbox tag=PWS
typedef struct {
    uint8_t rail;
    uint8_t from_rail; /* what feeds this one, or IOTDATA_NODE_BB_PW_NO_RAIL for a root */
    uint8_t type;      /* iotdata_node_bb_pw_type_t */
    uint8_t form;      /* IOTDATA_NODE_BB_PW_FORM_* */
    uint8_t hz;        /* AC only */
    uint8_t chem;      /* storage only */
    uint8_t cells;     /* storage only: cells in series */
    int32_t nominal_mv, min_mv, max_mv;
    uint32_t capacity_mah; /* STORAGE: the volume  */
    uint32_t limit_mw;     /* FLOW: the rating     */
    uint16_t ratio_x100;   /* how it is measured.. */
    int16_t offset_mv;     /* ..and its calibration, so the numbers are still trustworthy later */
} iotdata_node_bb_power_source_t;

// @blackbox tag=PWD
typedef struct {
    uint8_t rail;
    char key[16];
    char value[48]; /* last in the line, so it may contain commas */
} iotdata_node_bb_power_detail_t;

#define IOTDATA_NODE_BB_POWER_EVENT_INIT(rail_) \
    { .event = IOTDATA_NODE_BB_PW_SAMPLE, .rail = (rail_), .mv = IOTDATA_NODE_BB_PW_NO_I32, .ua = IOTDATA_NODE_BB_PW_NO_I32, .mw = IOTDATA_NODE_BB_PW_NO_I32, .pct = IOTDATA_NODE_BB_PW_NO_PCT, .degc = IOTDATA_NODE_BB_PW_NO_DEGC, .flags = 0 }

#define IOTDATA_NODE_BB_POWER_SOURCE_INIT(rail_, type_) \
    { .rail = (rail_), \
      .from_rail = IOTDATA_NODE_BB_PW_NO_RAIL, \
      .type = (uint8_t)(type_), \
      .form = IOTDATA_NODE_BB_PW_FORM_DC, \
      .hz = 0, \
      .chem = IOTDATA_NODE_BB_PW_CHEM_NONE, \
      .cells = 0, \
      .nominal_mv = IOTDATA_NODE_BB_PW_NO_I32, \
      .min_mv = IOTDATA_NODE_BB_PW_NO_I32, \
      .max_mv = IOTDATA_NODE_BB_PW_NO_I32, \
      .capacity_mah = IOTDATA_NODE_BB_PW_NO_U32, \
      .limit_mw = IOTDATA_NODE_BB_PW_NO_U32, \
      .ratio_x100 = 0, \
      .offset_mv = 0 }

extern const blackbox_struct_config_t iotdata_node_blackbox_config_power;
extern const blackbox_struct_config_t iotdata_node_blackbox_config_power_source;
extern const blackbox_struct_config_t iotdata_node_blackbox_config_power_detail;

/* Convenience: record a power state, a rail description, or one detail, against any handle. */
static inline int iotdata_node_blackbox_power(blackbox_handle_t *h, const iotdata_node_bb_power_event_t *const r) {
    return blackbox_insert(h, &iotdata_node_blackbox_config_power, r);
}

static inline int iotdata_node_blackbox_power_source(blackbox_handle_t *h, const iotdata_node_bb_power_source_t *const r) {
    return blackbox_insert(h, &iotdata_node_blackbox_config_power_source, r);
}

static inline int iotdata_node_blackbox_power_detail(blackbox_handle_t *h, const uint8_t rail, const char *const key, const char *const value) {
    iotdata_node_bb_power_detail_t r = { .rail = rail, .key = { 0 }, .value = { 0 } };
    (void)snprintf(r.key, sizeof(r.key), "%s", key ? key : "");
    (void)snprintf(r.value, sizeof(r.value), "%s", value ? value : "");
    return blackbox_insert(h, &iotdata_node_blackbox_config_power_detail, &r);
}

#if IOTDATA_NODE_DIAGNOSTICS

static inline void iotdata_node_diagnostics_power(const iotdata_node_bb_power_event_t *const r) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_power(&_iotdata_node_diagnostics_handle, r);
}

static inline void iotdata_node_diagnostics_power_source(const iotdata_node_bb_power_source_t *const r) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_power_source(&_iotdata_node_diagnostics_handle, r);
}

static inline void iotdata_node_diagnostics_power_detail(const uint8_t rail, const char *const key, const char *const value) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_power_detail(&_iotdata_node_diagnostics_handle, rail, key, value);
}

#else /* !IOTDATA_NODE_DIAGNOSTICS -- compiled out, and every call site still type-checks */

static inline void iotdata_node_diagnostics_power(__attribute__((unused)) const iotdata_node_bb_power_event_t *const r) {
}
static inline void iotdata_node_diagnostics_power_source(__attribute__((unused)) const iotdata_node_bb_power_source_t *const r) {
}
static inline void iotdata_node_diagnostics_power_detail(__attribute__((unused)) const uint8_t rail, __attribute__((unused)) const char *const key, __attribute__((unused)) const char *const value) {
}

#endif /* IOTDATA_NODE_DIAGNOSTICS */

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE TWO-RAIL STORY, which is what a node running on stored energy has to tell
//
// A STORE feeding a REGULATED rail is the shape of every battery, supercap or solar node, and the
// three records it wants are always the same three: what the store IS (once), how it is MEASURED
// (once), and what it is DOING (often). What varies is entirely NUMBERS -- chemistry, bounds,
// capacity, a divider ratio, two thresholds -- so they arrive here as data and nothing below this
// line knows what a battery driver is.
//
// IT USED TO, AND THAT IS THE POINT OF THIS SECTION (2026-12-03). This logic lived in
// iotdata_node_diagnostics_battery.h, where it read battery_profile(), battery_percent_of(),
// BATTERY_PCT_LOW, BATTERY_TYPE, PIN_BATTERY_ADC and the board's divider capacitor DIRECTLY -- so
// it could not be mandatory (a mandatory header must not depend on application constants), could
// not be compiled by anything but an ESP32 app with that hardware, and **could not be tested at
// all**. Matt's correction was that none of those are real dependencies: they are arguments the
// code was reading instead of being handed. Inverted, the producer is generic, mandatory, and host
// testable -- and the driver glue that remains is six lines in the application that owns the board.
//
// THE RAIL NUMBERS ARE A CONVENTION AND NOT A RULE: a node with two rails uses these two, and a
// node with a panel, a charger and three outputs numbers its own and calls the record functions
// above directly. This layer is the common case, not the ceiling.
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_BB_PW_RAIL_STORE  0u /* the cell or the cap bank: what holds the energy      */
#define IOTDATA_NODE_BB_PW_RAIL_SUPPLY 1u /* the regulated rail it feeds -- what the BOD watches  */

typedef struct {
    bool present;   /* is the store actually fitted: a node may run without one               */
    uint8_t chem;   /* IOTDATA_NODE_BB_PW_CHEM_*: the CALLER maps its own battery type onto it */
    uint8_t cells;  /* in series                                                              */
    int32_t min_mv; /* the usable floor and ceiling, which are a property of the PROFILE and   */
    int32_t max_mv; /* of temperature, so the caller resolves them rather than this layer      */
    uint32_t capacity_mah;
    uint16_t ratio_x100;       /* how it is measured, and ..                                          */
    int16_t offset_mv;         /* .. its calibration, so the numbers stay trustworthy later           */
    uint8_t pct_low;           /* the two thresholds, because WHERE low is belongs to the pack and the */
    uint8_t pct_critical;      /* application, not here                                              */
    int32_t supply_nominal_mv; /* what the regulator makes                                     */
    const char *measured;      /* a PWD for the store: "gpio0/100nf", or NULL                  */
    const char *supply_floor;  /* a PWD for the supply: "lvl7", or NULL                        */
} iotdata_node_bb_power_board_t;

/* WHICH EVENT A READING IS, from the reading and the one before it. The thresholds are arguments
   for the same reason everything else here is: a 10% floor is a property of a pack and a duty
   cycle. CROSSINGS, not levels -- a node at 8% does not record CRITICAL every cycle for a week,
   it records it once and then samples; which also means a reader seeing CRITICAL twice is seeing
   a pack that recovered and fell again, and that is information. */
static inline iotdata_node_bb_pw_event_t iotdata_node_bb_pw_event_of(const uint32_t cycles, const uint8_t was_pct, const uint8_t now_pct, const uint8_t pct_low, const uint8_t pct_critical) {
    if (cycles <= 1u)
        return IOTDATA_NODE_BB_PW_BOOT;
    if (was_pct != IOTDATA_NODE_BB_PW_NO_PCT) {
        if (now_pct < pct_critical && was_pct >= pct_critical)
            return IOTDATA_NODE_BB_PW_CRITICAL;
        if (now_pct <= pct_low && was_pct > pct_low)
            return IOTDATA_NODE_BB_PW_LOW;
    }
    return IOTDATA_NODE_BB_PW_SAMPLE;
}

/* WHAT THE RAILS ARE. Once per boot, and on change. */
static inline void iotdata_node_diagnostics_power_board(const iotdata_node_bb_power_board_t *const b) {
    if (b) {
        if (b->present) {
            iotdata_node_bb_power_source_t store = IOTDATA_NODE_BB_POWER_SOURCE_INIT(IOTDATA_NODE_BB_PW_RAIL_STORE, IOTDATA_NODE_BB_PW_TYPE_BATTERY);
            store.chem = b->chem;
            store.cells = b->cells;
            store.min_mv = b->min_mv;
            store.max_mv = b->max_mv;
            store.capacity_mah = b->capacity_mah;
            store.ratio_x100 = b->ratio_x100;
            store.offset_mv = b->offset_mv;
            iotdata_node_diagnostics_power_source(&store);
            if (b->measured)
                iotdata_node_diagnostics_power_detail(IOTDATA_NODE_BB_PW_RAIL_STORE, "adc", b->measured);
        }
        /* THE SUPPLY RAIL IS RECORDED EITHER WAY, and that is deliberate: it is the rail the
           brownout detector watches, so the floor at which this node actually STOPS is a property
           of the regulator and the BOD level rather than of the cell -- true whether a cell is
           fitted or not. */
        iotdata_node_bb_power_source_t supply = IOTDATA_NODE_BB_POWER_SOURCE_INIT(IOTDATA_NODE_BB_PW_RAIL_SUPPLY, IOTDATA_NODE_BB_PW_TYPE_REGULATED);
        supply.from_rail = b->present ? (uint8_t)IOTDATA_NODE_BB_PW_RAIL_STORE : (uint8_t)IOTDATA_NODE_BB_PW_NO_RAIL;
        supply.nominal_mv = b->supply_nominal_mv;
        iotdata_node_diagnostics_power_source(&supply);
        if (b->supply_floor)
            iotdata_node_diagnostics_power_detail(IOTDATA_NODE_BB_PW_RAIL_SUPPLY, "bod", b->supply_floor);
    }
}

/* WHAT THE STORE IS DOING. `degc` is a POINTER so that absent stays distinguishable from a genuine
   0 degC -- the same reason `ua` and `mw` go out absent here: nothing on a node like this measures
   current, and an absent field says so where a zero would lie. */
static inline void iotdata_node_diagnostics_power_reading(const iotdata_node_bb_power_board_t *const b, const int32_t mv, const uint8_t pct, const bool charging, const int8_t *const degc, const uint32_t cycles, const uint8_t was_pct) {
    if (b) {
        iotdata_node_bb_power_event_t s = IOTDATA_NODE_BB_POWER_EVENT_INIT(IOTDATA_NODE_BB_PW_RAIL_STORE);
        s.event = (uint8_t)iotdata_node_bb_pw_event_of(cycles, was_pct, pct, b->pct_low, b->pct_critical);
        s.mv = mv;
        s.pct = pct;
        if (degc)
            s.degc = *degc;
        s.flags = (uint8_t)(IOTDATA_NODE_BB_PW_FLAG_PRESENT | (charging ? IOTDATA_NODE_BB_PW_FLAG_CHARGING : IOTDATA_NODE_BB_PW_FLAG_DISCHARGING) | ((pct <= b->pct_low) ? IOTDATA_NODE_BB_PW_FLAG_LOW : 0u) |
                            ((pct < b->pct_critical) ? IOTDATA_NODE_BB_PW_FLAG_CRITICAL : 0u));
        iotdata_node_diagnostics_power(&s);
    }
}

/* WHERE THE FLOOR ACTUALLY IS, recorded on the way back up from a brownout: the last reading taken
   BEFORE the node died is the only measurement of the voltage at which this hardware stops, and it
   cannot be taken at the time. */
static inline void iotdata_node_diagnostics_power_floor(const int32_t mv) {
    iotdata_node_bb_power_event_t pre = IOTDATA_NODE_BB_POWER_EVENT_INIT(IOTDATA_NODE_BB_PW_RAIL_STORE);
    pre.event = IOTDATA_NODE_BB_PW_BROWNOUT_PRE;
    pre.mv = mv;
    pre.flags = (uint8_t)(IOTDATA_NODE_BB_PW_FLAG_PRESENT | IOTDATA_NODE_BB_PW_FLAG_CRITICAL);
    iotdata_node_diagnostics_power(&pre);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// IMPLEMENTATION
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_BLACKBOX_IMPLEMENTATION

/* Fields are positional and MAY BE EMPTY, which sscanf cannot express, so the decoders walk to a
   field and parse from there -- strtol stops at the comma of its own accord, and an empty field
   yields the caller's "unknown". The walkers themselves are the core's: see iotdata_node_bb__field.
   The value of a PWD is last so it may contain commas. */

static int iotdata_node_bb__enc_power(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_power_event_t *r = (const iotdata_node_bb_power_event_t *)data;
    char mv[12], ua[12], mw[12], pct[5], degc[6];
    _IOTDATA_NODE_BB_NUM(mv, r->mv, IOTDATA_NODE_BB_PW_NO_I32);
    _IOTDATA_NODE_BB_NUM(ua, r->ua, IOTDATA_NODE_BB_PW_NO_I32);
    _IOTDATA_NODE_BB_NUM(mw, r->mw, IOTDATA_NODE_BB_PW_NO_I32);
    _IOTDATA_NODE_BB_NUM(pct, r->pct, IOTDATA_NODE_BB_PW_NO_PCT);
    _IOTDATA_NODE_BB_NUM(degc, r->degc, IOTDATA_NODE_BB_PW_NO_DEGC);
    return snprintf(out, n, "%u,%u,%s,%s,%s,%s,%s,%u", (unsigned)r->event, (unsigned)r->rail, mv, ua, mw, pct, degc, (unsigned)r->flags);
}
static int iotdata_node_bb__dec_power(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_power_event_t *r = (iotdata_node_bb_power_event_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 1)))
        return -1; /* event and rail are the only two that are never absent */
    r->event = (uint8_t)iotdata_node_bb__field_num(in, 0, 0);
    r->rail = (uint8_t)iotdata_node_bb__field_num(in, 1, IOTDATA_NODE_BB_PW_NO_RAIL);
    r->mv = (int32_t)iotdata_node_bb__field_num(in, 2, IOTDATA_NODE_BB_PW_NO_I32);
    r->ua = (int32_t)iotdata_node_bb__field_num(in, 3, IOTDATA_NODE_BB_PW_NO_I32);
    r->mw = (int32_t)iotdata_node_bb__field_num(in, 4, IOTDATA_NODE_BB_PW_NO_I32);
    r->pct = (uint8_t)iotdata_node_bb__field_num(in, 5, IOTDATA_NODE_BB_PW_NO_PCT);
    r->degc = (int8_t)iotdata_node_bb__field_num(in, 6, IOTDATA_NODE_BB_PW_NO_DEGC);
    r->flags = (uint8_t)iotdata_node_bb__field_num(in, 7, 0);
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_power = { "PWE", iotdata_node_bb__enc_power, iotdata_node_bb__dec_power, true /* a power EVENT is what precedes the brownout that would eat the staged window (I.12) */ };

static int iotdata_node_bb__enc_power_source(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_power_source_t *r = (const iotdata_node_bb_power_source_t *)data;
    char nom[12], lo[12], hi[12], cap[12], lim[12], ratio[8], off[8];
    _IOTDATA_NODE_BB_NUM(nom, r->nominal_mv, IOTDATA_NODE_BB_PW_NO_I32);
    _IOTDATA_NODE_BB_NUM(lo, r->min_mv, IOTDATA_NODE_BB_PW_NO_I32);
    _IOTDATA_NODE_BB_NUM(hi, r->max_mv, IOTDATA_NODE_BB_PW_NO_I32);
    _IOTDATA_NODE_BB_NUM(cap, r->capacity_mah, IOTDATA_NODE_BB_PW_NO_U32);
    _IOTDATA_NODE_BB_NUM(lim, r->limit_mw, IOTDATA_NODE_BB_PW_NO_U32);
    _IOTDATA_NODE_BB_NUM(ratio, r->ratio_x100, 0);
    _IOTDATA_NODE_BB_NUM(off, r->offset_mv, 0);
    return snprintf(out, n, "%u,%u,%u,%u,%u,%u,%u,%s,%s,%s,%s,%s,%s,%s", (unsigned)r->rail, (unsigned)r->from_rail, (unsigned)r->type, (unsigned)r->form, (unsigned)r->hz, (unsigned)r->chem, (unsigned)r->cells, nom, lo, hi, cap, lim, ratio,
                    off);
}
static int iotdata_node_bb__dec_power_source(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_power_source_t *r = (iotdata_node_bb_power_source_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 2)))
        return -1;
    r->rail = (uint8_t)iotdata_node_bb__field_num(in, 0, IOTDATA_NODE_BB_PW_NO_RAIL);
    r->from_rail = (uint8_t)iotdata_node_bb__field_num(in, 1, IOTDATA_NODE_BB_PW_NO_RAIL);
    r->type = (uint8_t)iotdata_node_bb__field_num(in, 2, IOTDATA_NODE_BB_PW_TYPE_UNKNOWN);
    r->form = (uint8_t)iotdata_node_bb__field_num(in, 3, IOTDATA_NODE_BB_PW_FORM_DC);
    r->hz = (uint8_t)iotdata_node_bb__field_num(in, 4, 0);
    r->chem = (uint8_t)iotdata_node_bb__field_num(in, 5, IOTDATA_NODE_BB_PW_CHEM_NONE);
    r->cells = (uint8_t)iotdata_node_bb__field_num(in, 6, 0);
    r->nominal_mv = (int32_t)iotdata_node_bb__field_num(in, 7, IOTDATA_NODE_BB_PW_NO_I32);
    r->min_mv = (int32_t)iotdata_node_bb__field_num(in, 8, IOTDATA_NODE_BB_PW_NO_I32);
    r->max_mv = (int32_t)iotdata_node_bb__field_num(in, 9, IOTDATA_NODE_BB_PW_NO_I32);
    r->capacity_mah = (uint32_t)iotdata_node_bb__field_num(in, 10, IOTDATA_NODE_BB_PW_NO_U32);
    r->limit_mw = (uint32_t)iotdata_node_bb__field_num(in, 11, IOTDATA_NODE_BB_PW_NO_U32);
    r->ratio_x100 = (uint16_t)iotdata_node_bb__field_num(in, 12, 0);
    r->offset_mv = (int16_t)iotdata_node_bb__field_num(in, 13, 0);
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_power_source = { "PWS", iotdata_node_bb__enc_power_source, iotdata_node_bb__dec_power_source, false /* a source reading, not an event */ };

static int iotdata_node_bb__enc_power_detail(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_power_detail_t *r = (const iotdata_node_bb_power_detail_t *)data;
    return snprintf(out, n, "%u,%s,%s", (unsigned)r->rail, r->key, r->value);
}
static int iotdata_node_bb__dec_power_detail(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_power_detail_t *r = (iotdata_node_bb_power_detail_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 1)))
        return -1;
    r->rail = (uint8_t)iotdata_node_bb__field_num(in, 0, IOTDATA_NODE_BB_PW_NO_RAIL);
    iotdata_node_bb__field_str(in, 1, r->key, sizeof(r->key), false);
    iotdata_node_bb__field_str(in, 2, r->value, sizeof(r->value), true);
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_power_detail = { "PWD", iotdata_node_bb__enc_power_detail, iotdata_node_bb__dec_power_detail, false /* detail beside a reading */ };

#endif /* IOTDATA_NODE_BLACKBOX_IMPLEMENTATION */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_DIAGNOSTICS_POWER_H */
