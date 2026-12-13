#ifndef IOTDATA_NODE_DOWN_H
#define IOTDATA_NODE_DOWN_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_down.h - flooding, holding and delivering a downstream frame.
//
// The design and its reasoning are in iotdata-specs/NOTES_DOWNSTREAM.md. In brief:
//
// A down frame (sequence == IOTDATA_SEQUENCE_DOWN, station == the TARGET) has no identity of its
// own -- its sequence is invariant, so two downs to one station differ only in their content. The
// key is therefore THE HASH OF THE WHOLE FRAME, which is exactly (station, sequence, variant,
// content) and gets broadcast right for free because the broadcast id is in those same bytes.
//
// FLOODED, NOT ROUTED, AND DEDUP IS WHAT STOPS IT. A node rebroadcasts each distinct frame exactly
// once and throws every copy that comes back, so propagation is bounded by the number of nodes
// rather than by a hop count -- just as well, since the header has no room for one. That single
// rebroadcast is also the first delivery attempt: it reaches every listening relay and any station
// awake at that moment.
//
// HELD IN A TABLE OF STATIONS, EACH WITH SLOTS. Broadcast is not a special case: it is a
// pseudo-station at index 0 whose id is IOTDATA_STATION_BROADCAST, holding slots like any other.
// A slot carries a hash, an arrival time, and a buffer OR NOT: a slot with no buffer is pure dedup
// memory, which is the common case and what bounds the cost of a wide flood.
//
// A NEW (station, content) IS A NEW DOWN. It never replaces an older one -- coexistence, not
// supersede -- because nothing here can know that a second command was meant to cancel the first.
//
// THERE IS NO UNILATERAL RESEND. Every transmission is either the opportunistic rebroadcast on
// arrival, or a targeted send when a window is known to be open. Nothing retries on a timer,
// because there is no acknowledgement anywhere on this path: a frame either went on the air or it
// did not, so there is no "lost" to detect and nothing a retry could be driven from. A command
// that misses is the ORIGINATOR's problem, and its remedy is a new frame -- which, being
// content-addressed, has to differ (see IOTDATA_NODE_TLV_DISCRIMINATOR).
//
// TWO DIFFERENCES ONLY, for broadcast: no window is ever announced for the broadcast id, so it is
// never delivered-and-discarded the way a unicast is; and when a station's window opens, the
// candidates are its own slots AND the broadcast slots, interleaved strictly by arrival time so a
// burst of unicast cannot starve a broadcast. A broadcast is kept after sending, with a per-station
// record of having been given it, and the expiry of THAT record is the cyclic resend.
//
// FRAMES LIVE IN A POOL (d_module_buffers.h) which the caller supplies -- a slot holds a
// REFERENCE, not a copy, so a held frame is delivered by handing the handle to a transmit queue
// rather than copying bytes, and held frames appear in the same accounting as every other frame.
// This is a LONG-TERM holder: size the pool for in-flight frames PLUS the slots here, or a table
// full of commands for sleeping nodes starves the traffic that would wake them.
//
// INCLUDE AFTER iotdata_node.h: the window rules read a RECEIVE advertisement, so this header now
// depends on that parsing rather than only on the framing.
//
// -----------------------------------------------------------------------------------------------------------------------------------------

/* How many distinct targets can be tracked at once, including the broadcast pseudo-station. Wider
   than the stations a node can actually DELIVER to, deliberately: dup memory has to cover every
   target the flood mentions, delivery only covers neighbours we hear. */
#ifndef IOTDATA_NODE_DOWN_STATIONS
#define IOTDATA_NODE_DOWN_STATIONS 64
#endif

/* Concurrent downs per target, and with it the depth of that target's dup memory. Slots are cheap
   and BUFFERS ARE NOT: the pool bounds how many frames can actually be held at once, so raising
   this buys dedup depth -- which is what a content transfer needs, since a chunk response has to
   be recognised as a duplicate when several relays answer the same request -- without raising the
   number of frames in flight. */
#ifndef IOTDATA_NODE_DOWN_SLOTS
#define IOTDATA_NODE_DOWN_SLOTS 16
#endif

/* Broadcasts a station is remembered as having been given. Its size is the IMPLICIT repeat period:
 * under broadcast pressure the oldest record is overwritten and the station becomes eligible for
 * that broadcast again, sooner than the explicit interval below would allow.
 *
 * SIXTEEN, up from four on 2026-11-25, because these records now carry a COUNT as well as a date
 * (see TOLD_MAX below) and a count has to survive a whole campaign to mean anything. The length of
 * a campaign is what sized this: an offer may be re-stated every IOTDATA_NODE_CONTENT_READVERTISE_S
 * (twelve hours) up to IOTDATA_NODE_CONTENT_READVERTISE_MAX (eight) times, so a count must live
 * about four days -- and in four days a station can be told about every row in the offers table
 * (IOTDATA_NODE_CONTENT_MANIFESTS_MAX, which is eight) plus whatever else broadcasts: survey
 * directives, broadcast commands, revocations. Eight slots would be the offers table with no
 * headroom at all, where one broadcast command costs a count. Sixteen is that plus room; thirty-two
 * buys headroom nothing uses yet, at 12 KB more on a relay.
 *
 * IT IS STILL A CACHE, and the eviction rule is what makes it safe to keep policy in one -- see
 * _iotdata_node_down_sent_record(). More slots alone would only have made a lost count rarer and
 * harder to reproduce. */
#ifndef IOTDATA_NODE_DOWN_SENT_SLOTS
#define IOTDATA_NODE_DOWN_SENT_SLOTS 16
#endif

/* HOW MANY TIMES ONE STATION IS TOLD ABOUT ONE TOPIC, before this node stops handing it over. 0 is
 * no limit, which is what every topic without one gets.
 *
 * THE POINT IS SOMEBODY ELSE'S BATTERY, and it is the per-station half of a pair. The other half is
 * IOTDATA_NODE_CONTENT_READVERTISE_MAX, which caps how many times the CADENCE states an offer at
 * all -- fleet-wide by construction, because an advertisement is a broadcast. This half is where
 * the per-station dimension actually exists: one frame is held once and handed into each station's
 * window separately, so a count kept HERE is per station and a late joiner still gets its own full
 * allowance of a campaign that began while it was asleep.
 *
 * A TOPIC, NOT A FRAME HASH, and that distinction is the whole reason this lives here rather than
 * being a slot flag: every re-statement of an offer is a NEW frame -- the generation bumps, the
 * bytes differ, the hash differs -- so a count against a hash would reset twice a day and bound
 * nothing. The offerer supplies a stable identity instead (for CONTENT, the content id), and
 * iotdata_node_down_topic_forget() is how an operator starts a campaign over. */
#ifndef IOTDATA_NODE_DOWN_TOLD_MAX_DEFAULT
#define IOTDATA_NODE_DOWN_TOLD_MAX_DEFAULT 8u
#endif

/* How long a held unicast stays worth delivering. Compile-time values are STARTING points: firmware
   boots with them and calls the setters once its own configuration is loaded. */
#ifndef IOTDATA_NODE_DOWN_TTL_MS_DEFAULT
#define IOTDATA_NODE_DOWN_TTL_MS_DEFAULT (24UL * 60UL * 60UL * 1000UL) /* a day */
#endif

/* The same for a broadcast, longer: it is addressed to a population rather than to one node, so it
   has to outlive the sleep cycle of the slowest member of that population. */
#ifndef IOTDATA_NODE_DOWN_TTL_BCAST_MS_DEFAULT
#define IOTDATA_NODE_DOWN_TTL_BCAST_MS_DEFAULT (7UL * 24UL * 60UL * 60UL * 1000UL) /* a week */
#endif

/* The EXPLICIT cyclic resend: once this long has passed since a station was given a broadcast, it
   is eligible to be given it again. Broadcasts are important enough to want repeating. */
#ifndef IOTDATA_NODE_DOWN_REPEAT_MS_DEFAULT
#define IOTDATA_NODE_DOWN_REPEAT_MS_DEFAULT (5UL * 24UL * 60UL * 60UL * 1000UL) /* five days */
#endif

/* The ceiling, and it is not arbitrary. Times here are uint32 MILLISECONDS to match the transmit
   queue and the loop's clock, and that clock wraps every 49.7 days; ordering "before" from "after"
   across a wrap works over less than half of that. So no interval may exceed ~24.8 days. A site
   wanting longer needs a seconds-resolution clock, not a bigger constant -- and note these are
   UPTIME intervals, so a repeat longer than the time between reboots will rarely fire. */
#define IOTDATA_NODE_DOWN_TTL_MS_MAX (24UL * 24UL * 60UL * 60UL * 1000UL)

#if IOTDATA_NODE_DOWN_TTL_MS_DEFAULT > IOTDATA_NODE_DOWN_TTL_MS_MAX || IOTDATA_NODE_DOWN_TTL_BCAST_MS_DEFAULT > IOTDATA_NODE_DOWN_TTL_MS_MAX || IOTDATA_NODE_DOWN_REPEAT_MS_DEFAULT > IOTDATA_NODE_DOWN_TTL_MS_MAX
#error "a down interval exceeds what a wrapping 32-bit millisecond clock can order"
#endif

/* How often the tick actually scans. Against thresholds measured in hours or days, scanning every
   loop pass buys resolution nobody can use, so the tick costs one comparison per cycle and walks
   the table on this interval -- which is therefore the resolution of every expiry above. 0 scans
   every call, which is what a test driving expiry directly asks for. */
#ifndef IOTDATA_NODE_DOWN_SCAN_MS_DEFAULT
#define IOTDATA_NODE_DOWN_SCAN_MS_DEFAULT (15UL * 1000UL)
#endif

/* Which TLV type a held frame is assumed to carry, for the RECEIVE types mask. A slot does not
   record what is inside its frame -- nothing here decodes one -- so the gate is on the type that
   downstream traffic overwhelmingly is. Per-slot typing is a later refinement.
   REQUEST SINCE THE SPLIT (2026-11-27), and the change is the assumption staying true rather than
   the assumption changing: polls -- `stat`, `vers`, `conf` -- are nearly all of what goes down a
   link, and verbs like `boot` are rare. They were one type, so the constant did not have to choose;
   now they are two and the common one is REQUEST. Nothing stores a types mask yet (no producer
   writes IOTDATA_NODE_RECEIVE_TYPES, so iotdata_node_receive_accepts() admits everything), so this
   gates nothing today and is a default waiting for the refinement above. */
#ifndef IOTDATA_NODE_DOWN_ASSUMED_TYPE
#define IOTDATA_NODE_DOWN_ASSUMED_TYPE IOTDATA_NODE_TLV_REQUEST
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

typedef struct {
    uint32_t hash;         /* of the whole frame; 0 = the slot is empty */
    uint32_t arrived_ms;   /* when this frame first reached us: the ordering key for delivery */
    buffer_handle_t frame; /* BUFFER_NONE when only the dup is being tracked */
    /* WHAT THIS FRAME IS ABOUT, if the offerer said: a stable identity that outlives the frame, so
       that re-statements of one thing can be counted per station (see TOLD_MAX). 0 is "no topic",
       which is every frame offered through iotdata_node_down_offer() and is counted against the
       hash as it always was. */
    uint32_t topic;
} iotdata_node_down_slot_t;

typedef struct {
    uint32_t hash;    /* a broadcast this station has been given; 0 = empty */
    uint32_t sent_ms; /* when, so the record can expire and let it be given again */
    /* AND WHAT IT WAS ABOUT, where the frame carried a topic: then the record keys on the TOPIC and
       outlives the frame, which is what lets `count` bound re-statements rather than repeats. */
    uint32_t topic;
    uint8_t count; /* how many times this station has been given this topic */
} iotdata_node_down_sent_t;

typedef struct {
    uint16_t station;      /* 0 = unused (station 0 is never assignable); [0] is always broadcast */
    uint32_t down_last_ms; /* last arrival for this target, for eviction ordering */
    bool window_seen;      /* have we ever snooped a RECEIVE from it: whether we can deliver at all */
    uint32_t window_ms;    /* what it advertises, or the system default */
    uint32_t window_at_ms; /* when we last saw it open one */
    /* WHERE THAT INSTANT CAME FROM, AND IT IS NOT THE SAME KIND OF FACT (I.7(b)). Two statements
       reach `window_at_ms` and only one of them is EVIDENCE:
         - "I am listening NOW"      -- delay 0, heard this instant. We have a witness.
         - "I will be listening in N" -- a countdown, from a report that may be hours old.
       The second is arithmetic about a node we have not heard from since, and the node's own window
       RIDES ITS TRANSMIT CADENCE rather than its stated interval, so the believed opening and the
       real one overlap about 1.7% of the time at the shipped defaults. The table used to treat both
       the same and DISCARD the only copy of a command on either -- transmit once, hold nothing --
       so a command could be lost to a sum, with every counter in the system reading zero.
       Re-stated on every snoop, so it tracks the latest thing the station said rather than the
       best thing it ever said. */
    bool window_witnessed;
    /* WHAT THAT WINDOW IS FOR, as the station stated it: a bitmask over CONTENT's KIND vocabulary,
       0 meaning anything (U2). Kept beside the length and the instant because it is the same fact
       about the same window, and kept HERE because this table is the one thing the gateway and the
       relay already share about a station they can reach -- so storing it cost neither of them a
       line. NOTHING READS IT YET: see the note on the accessor below. */
    uint16_t window_kinds;
    /* THIS STATION'S OWN TOLD CAP, 0 = use the table's. A per-station value because the whole point
       is that nodes differ: a mains-powered relay can be told anything as often as you like, and a
       sensor on a coin cell cannot. Policy in an evictable record would be wrong, so this is on the
       STATION and not in sent[] -- a station row is evicted only when the table runs out of
       stations, where a sent record is evicted whenever sixteen topics compete. */
    uint8_t told_max;
    iotdata_node_down_slot_t slot[IOTDATA_NODE_DOWN_SLOTS];
    iotdata_node_down_sent_t sent[IOTDATA_NODE_DOWN_SENT_SLOTS];
} iotdata_node_down_station_t;

typedef struct {
    buffer_pool_t *pool;
    iotdata_node_down_station_t station[IOTDATA_NODE_DOWN_STATIONS];
    int count; /* entries in use, [0] included */
    uint32_t ttl_ms, ttl_bcast_ms, repeat_ms;
    uint8_t told_max; /* the default cap for a topic, per station; 0 = no limit */
    uint32_t scan_ms, scan_last_ms;
    uint32_t stat_stored, stat_tracked, stat_dup, stat_delivered, stat_delivered_bcast, stat_expired, stat_evicted_slot, stat_evicted_station;
} iotdata_node_down_t;

/* What offering a frame decided. Everything except DUP means "put it on the air". */
typedef enum {
    IOTDATA_NODE_DOWN_DUP = 0, /* seen before: throw it, and stay quiet -- that silence bounds the flood */
    IOTDATA_NODE_DOWN_STORED,  /* new, and held for a window we expect to see */
    IOTDATA_NODE_DOWN_TRACKED, /* new, dup remembered but not held: unreachable, or already delivered */
} iotdata_node_down_ev_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* SHOULD A REPEATER PUT THIS FRAME BACK ON THE AIR -- and that is the whole of what this answers.
 *
 * IT IS THE FLOODING NODE'S QUESTION, NOT AN ORIGINATOR'S (clarified 2026-12-08, I.8). A relay that
 * re-forwards a frame it has already seen IS the flood, so for it `DUP` means stay quiet. A GATEWAY
 * offers its own outbound frame to the same table for an unrelated reason -- to HOLD it until a
 * duty-cycled target's window opens -- and there `DUP` means "already queued for that station",
 * which is no reason to stay off the air: a held frame is one that has not been delivered. The
 * gateway therefore does not consult this, and is right not to; what arrives at a gateway from MQTT
 * is unique by construction, so it has nothing to dedup on the way down at all.
 *
 * THE NAME IS WHY I.8 READ A ROLE DIFFERENCE AS A DEFECT for five days, and why two of I.10's duty
 * answers were written claiming "an asymmetry nobody chose". A better name would say which caller
 * is asking -- `..._should_repeat()` -- and it is left as-is only because every call site is a
 * repeater today and a rename touches the relay's hot path. If a second originator appears, rename
 * it before adding the call. */
static inline bool iotdata_node_down_transmit(const iotdata_node_down_ev_t ev) {
    return ev != IOTDATA_NODE_DOWN_DUP;
}

static inline const char *iotdata_node_down_ev_name(const iotdata_node_down_ev_t ev) {
    switch (ev) {
    case IOTDATA_NODE_DOWN_STORED:
        return "stored";
    case IOTDATA_NODE_DOWN_TRACKED:
        return "tracked";
    case IOTDATA_NODE_DOWN_DUP:
    default:
        return "duplicate";
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* FNV-1a over the whole frame. 32 bits against a few hundred live slots is a ~10^-5 chance of a
   collision, and a collision silently drops one command; that is the accepted trade for 4 bytes a
   slot. Never returns 0, because 0 is how an empty slot says so. */
static inline uint32_t iotdata_node_down_hash(const uint8_t *const buf, const size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint32_t)buf[i];
        h *= 16777619u;
    }
    return h == 0u ? 1u : h;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE REMEDY, AND WHO IS MEANT TO USE IT
//
// Every table in this header keys on the hash above, so an originator that re-sends identical bytes
// is not re-sending a COMMAND -- it is re-sending a FRAME that each table has already seen, and
// each will throw it. That is correct and it is the whole design. It also means a DELIBERATE retry
// has to say so, and what it says it with is IOTDATA_NODE_TLV_DISCRIMINATOR: opaque bytes whose
// only job is to move the hash. The header has said so since it was written; this is the first
// thing in the tree that mints one.
//
// WHAT THE OPERATOR GETS WRONG WITHOUT IT depends on topology, which is the worst of the options:
// a repeat to a node we reach DIRECTLY is refused for IOTDATA_NODE_DOWN_ACTED_WINDOW_MS (thirty
// seconds, so a slow retry works and a quick one does not), and a repeat to a node reachable only
// THROUGH a relay is refused by that relay's hold table for IOTDATA_NODE_DOWN_TTL_MS_DEFAULT -- a
// DAY. Same click, same frame, two behaviours, neither announced.
//
// FOUR BYTES, AND THE WIDTH IS THE DECISION. The value must differ between two attempts made inside
// the longest window that would reject one, and the longest is the broadcast TTL at a week. Two
// bytes of milliseconds wrap every 65.5 seconds, so two retries a minute apart could collide and
// the second would vanish for a day with nothing anywhere to say why. Four wrap at 49.7 days,
// which clears a week with room to spare.
//
// STRICTLY INCREASING, NOT JUST THE TICK, because the tick is not fine enough on its own: two
// retries from a script land in the same millisecond, and two frames with the same discriminator
// are one frame again -- the exact bug this exists to prevent, reintroduced by the fix. So the
// value is the tick where the tick has moved and the last value plus one where it has not. Across
// the 49.7-day wrap it runs ahead of the tick for a while, which costs nothing: the only property
// required of it is NEVER REPEATING inside a week, and monotonic-with-a-step has that everywhere.
//
// NOBODY DECODES IT. It is not a timestamp, not an id, not a sequence number, and no receiver may
// read it as any of those -- it is entropy that happens to be cheap here. A node's TLV walk
// recognises the TYPE only so it can ignore the value without counting it UNKNOWN, which is the
// difference between "a manager sent me something I do not implement" (worth a counter, worth a
// diagnostic record) and "a manager told me this is a fresh attempt" (worth neither).
//
// NEVER ADDED AUTOMATICALLY. An originator that discriminated every frame would defeat every table
// here: a flood would not terminate, because no relay could recognise its own copy coming back,
// and a sleeping node would be handed four copies of one command. It is the operator saying "that
// did not land, genuinely try again" -- so it is a flag an operator sets, and it belongs nowhere
// near this table, which is behaving exactly as designed.
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN 4u

static uint32_t _iotdata_node_down_discriminator_last = 0u;

/* Writes IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN bytes of hash-changer, big-endian, and returns how
   many -- or 0 if there is no room, which a caller must treat as "send it undiscriminated" rather
   than as a failure: a command that goes out as a repeat is still better than one that does not go
   out at all. */
static inline size_t iotdata_node_down_discriminator(uint8_t *const out, const size_t size, const uint32_t now_ms) {
    if (out == NULL || size < (size_t)IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN)
        return 0u;
    uint32_t v = now_ms;
    if (v <= _iotdata_node_down_discriminator_last) /* same millisecond, or the tick wrapped */
        v = _iotdata_node_down_discriminator_last + 1u;
    _iotdata_node_down_discriminator_last = v;
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
    return (size_t)IOTDATA_NODE_DOWN_DISCRIMINATOR_LEN;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

// -----------------------------------------------------------------------------------------------------------------------------------------
// WHAT WE HAVE ALREADY ACTED ON
//
// A down frame addressed to US arrives once per PATH: every gateway that holds it sends it, and
// every relay that heard it passes it on. Acting on each copy answers it each time -- one
// `conf-set` came back as four config reports. The bytes are identical whichever way a copy came,
// because a down frame names its TARGET and carries no sender, so identical bytes inside a short
// window are one command.
//
// THE SAME RULE THE HOLD TABLE ALREADY APPLIES, for the frames that are NOT ours. This is it for
// the ones that are, and it lives here rather than in an application because every role needs it:
// the relay had it, the gateway did not, and the gateway therefore refused to act on a BROADCAST
// at all -- it could not tell another node's broadcast from the echo of its own. With this, it
// can: a node RECORDS ITS OWN ORIGINATIONS here, so the echo is a repeat by construction and
// broadcast stops being a special case. One model, every node.
//
// A DELIBERATE REPEAT AFTER THE WINDOW IS A NEW COMMAND and is acted on, which is what makes the
// window short: re-sending something because it seemed not to arrive has to work.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_DOWN_ACTED_WINDOW_MS
#define IOTDATA_NODE_DOWN_ACTED_WINDOW_MS 30000u
#endif
#ifndef IOTDATA_NODE_DOWN_ACTED_SLOTS
#define IOTDATA_NODE_DOWN_ACTED_SLOTS 8
#endif

typedef struct {
    struct {
        uint32_t hash, at_ms;
    } slot[IOTDATA_NODE_DOWN_ACTED_SLOTS];
    uint32_t stat_repeats;
} iotdata_node_down_acted_t;

/* True if these exact bytes have been seen here inside the window -- and either way the frame is
   now recorded, so the NEXT copy is a repeat. Call it once per frame and act on the answer.
 *
 * ALSO THE WAY A NODE DISOWNS ITS OWN ORIGINATION: record a frame as it goes out and the copy that
   comes back off a relay is a repeat before anything can act on it. */
static inline bool iotdata_node_down_acted(iotdata_node_down_acted_t *const a, const uint8_t *const buf, const size_t len, const uint32_t now_ms) {
    if (a == NULL || buf == NULL || len == 0u)
        return false;
    const uint32_t hash = iotdata_node_down_hash(buf, len); /* never 0, so an empty slot never matches */
    int oldest = 0;
    for (int i = 0; i < IOTDATA_NODE_DOWN_ACTED_SLOTS; i++) {
        if (a->slot[i].hash == hash && (now_ms - a->slot[i].at_ms) < (uint32_t)IOTDATA_NODE_DOWN_ACTED_WINDOW_MS) {
            a->stat_repeats++;
            return true;
        }
        if ((now_ms - a->slot[i].at_ms) > (now_ms - a->slot[oldest].at_ms))
            oldest = i;
    }
    a->slot[oldest].hash = hash;
    a->slot[oldest].at_ms = now_ms;
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_down_init(iotdata_node_down_t *const ds, buffer_pool_t *const pool) {
    *ds = (iotdata_node_down_t){ 0 };
    ds->pool = pool;
    ds->ttl_ms = IOTDATA_NODE_DOWN_TTL_MS_DEFAULT;
    ds->ttl_bcast_ms = IOTDATA_NODE_DOWN_TTL_BCAST_MS_DEFAULT;
    ds->repeat_ms = IOTDATA_NODE_DOWN_REPEAT_MS_DEFAULT;
    ds->told_max = (uint8_t)IOTDATA_NODE_DOWN_TOLD_MAX_DEFAULT;
    ds->scan_ms = IOTDATA_NODE_DOWN_SCAN_MS_DEFAULT;
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++)
        for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++)
            ds->station[i].slot[j].frame = BUFFER_NONE;
    /* [0] is the broadcast pseudo-station, created here and never evicted: that is the whole of
       the "never evict broadcast" rule, and it makes its lookup a constant. */
    ds->station[0].station = IOTDATA_STATION_BROADCAST;
    ds->count = 1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_down_set_ttl_ms(iotdata_node_down_t *const ds, const uint32_t ttl_ms) {
    ds->ttl_ms = (ttl_ms > IOTDATA_NODE_DOWN_TTL_MS_MAX) ? (uint32_t)IOTDATA_NODE_DOWN_TTL_MS_MAX : ttl_ms;
}
static inline uint32_t iotdata_node_down_ttl_ms(const iotdata_node_down_t *const ds) {
    return ds->ttl_ms;
}
static inline void iotdata_node_down_set_ttl_bcast_ms(iotdata_node_down_t *const ds, const uint32_t ttl_ms) {
    ds->ttl_bcast_ms = (ttl_ms > IOTDATA_NODE_DOWN_TTL_MS_MAX) ? (uint32_t)IOTDATA_NODE_DOWN_TTL_MS_MAX : ttl_ms;
}
static inline uint32_t iotdata_node_down_ttl_bcast_ms(const iotdata_node_down_t *const ds) {
    return ds->ttl_bcast_ms;
}

/* THE DEFAULT TOLD CAP, for every station that has no value of its own. A compile-time starting
   point that firmware overrides once its configuration is loaded, exactly as the TTLs are. */
static inline void iotdata_node_down_set_told_max(iotdata_node_down_t *const ds, const uint8_t told_max) {
    ds->told_max = told_max;
}
static inline uint8_t iotdata_node_down_told_max(const iotdata_node_down_t *const ds) {
    return ds->told_max;
}

static inline void iotdata_node_down_set_repeat_ms(iotdata_node_down_t *const ds, const uint32_t repeat_ms) {
    ds->repeat_ms = (repeat_ms > IOTDATA_NODE_DOWN_TTL_MS_MAX) ? (uint32_t)IOTDATA_NODE_DOWN_TTL_MS_MAX : repeat_ms;
}
static inline uint32_t iotdata_node_down_repeat_ms(const iotdata_node_down_t *const ds) {
    return ds->repeat_ms;
}
static inline void iotdata_node_down_set_scan_ms(iotdata_node_down_t *const ds, const uint32_t scan_ms) {
    ds->scan_ms = scan_ms;
}
static inline uint32_t iotdata_node_down_scan_ms(const iotdata_node_down_t *const ds) {
    return ds->scan_ms;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Wrap-safe: the ceiling above guarantees an interval under half the clock's range, so an unsigned
   difference orders correctly across a wrap. */
static inline bool _iotdata_node_down_older(const uint32_t now_ms, const uint32_t then_ms, const uint32_t ttl_ms) {
    return ttl_ms != 0u && (uint32_t)(now_ms - then_ms) >= ttl_ms;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline iotdata_node_down_station_t *iotdata_node_down_station_find(iotdata_node_down_t *const ds, const uint16_t station) {
    if (station == IOTDATA_STATION_BROADCAST)
        return &ds->station[0];
    for (int i = 1; i < IOTDATA_NODE_DOWN_STATIONS; i++)
        if (ds->station[i].station == station)
            return &ds->station[i];
    return NULL;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint32_t iotdata_node_down_ttl_of(const iotdata_node_down_t *const ds, const iotdata_node_down_station_t *const st) {
    return (st->station == IOTDATA_STATION_BROADCAST) ? ds->ttl_bcast_ms : ds->ttl_ms;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void _iotdata_node_down_slot_release(iotdata_node_down_t *const ds, iotdata_node_down_slot_t *const sl) {
    if (sl->frame != BUFFER_NONE) {
        buffer_unref(ds->pool, sl->frame);
        sl->frame = BUFFER_NONE;
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void _iotdata_node_down_slot_clear(iotdata_node_down_t *const ds, iotdata_node_down_slot_t *const sl) {
    _iotdata_node_down_slot_release(ds, sl);
    sl->hash = 0u;
    sl->arrived_ms = 0u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* Does this station hold anything we could still put on the air for it? */
static inline bool iotdata_node_down_holds(iotdata_node_down_t *const ds, const uint16_t station) {
    const iotdata_node_down_station_t *const st = iotdata_node_down_station_find(ds, station);
    if (st != NULL)
        for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++)
            if (st->slot[j].frame != BUFFER_NONE)
                return true;
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* Is a window open for this station right now, and how much of it is left? */
static inline uint32_t iotdata_node_down_window_remaining_ms(const iotdata_node_down_station_t *const st, const uint32_t now_ms) {
    if (!st->window_seen)
        return 0u;
    const uint32_t elapsed_ms = (uint32_t)(now_ms - st->window_at_ms);
    return (elapsed_ms < st->window_ms) ? (st->window_ms - elapsed_ms) : 0u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* An entry to reuse when the table is full: one with nothing left to send first, then the one whose
   last down is oldest. Never index 0. Losing an entry loses its dup memory as well as its frames,
   which narrows flood suppression under station pressure -- accepted, not a bug. */
static inline iotdata_node_down_station_t *_iotdata_node_down_station_evict(iotdata_node_down_t *const ds) {
    int best = -1;
    bool best_idle = false;
    for (int i = 1; i < IOTDATA_NODE_DOWN_STATIONS; i++) {
        const iotdata_node_down_station_t *const st = &ds->station[i];
        bool idle = true;
        for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS && idle; j++)
            if (st->slot[j].frame != BUFFER_NONE)
                idle = false;
        if (best < 0 || (idle && !best_idle) || (idle == best_idle && (int32_t)(st->down_last_ms - ds->station[best].down_last_ms) < 0)) {
            best = i;
            best_idle = idle;
        }
    }
    iotdata_node_down_station_t *const st = &ds->station[best];
    for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++) {
        _iotdata_node_down_slot_clear(ds, &st->slot[j]);
        st->slot[j].frame = BUFFER_NONE;
    }
    ds->stat_evicted_station++;
    return st;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline iotdata_node_down_station_t *_iotdata_node_down_station_obtain(iotdata_node_down_t *const ds, const uint16_t station) {
    iotdata_node_down_station_t *st = iotdata_node_down_station_find(ds, station);
    if (st == NULL) {
        for (int i = 1; i < IOTDATA_NODE_DOWN_STATIONS; i++)
            if (ds->station[i].station == 0u) {
                ds->station[i].station = station;
                ds->count++;
                return &ds->station[i];
            }
        st = _iotdata_node_down_station_evict(ds);
        st->station = station;
    }
    return st;
}

/* AND ONE STATION'S OWN, which is the point of the pair: 0 puts it back on the default. It obtains
   the station row, because setting a policy for a node this table has not heard from yet is the
   normal case -- a manager says "this one is on a coin cell" before the node ever speaks. */
static inline void iotdata_node_down_set_station_told_max(iotdata_node_down_t *const ds, const uint16_t station, const uint8_t told_max) {
    iotdata_node_down_station_t *const st = _iotdata_node_down_station_obtain(ds, station);
    if (st != NULL)
        st->told_max = told_max;
}
static inline uint8_t iotdata_node_down_station_told_max(const iotdata_node_down_t *const ds, const uint16_t station) {
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++)
        if (ds->station[i].station == station)
            return (ds->station[i].told_max != 0u) ? ds->station[i].told_max : ds->told_max;
    return ds->told_max;
}

static inline iotdata_node_down_slot_t *_iotdata_node_down_slot_obtain(iotdata_node_down_t *const ds, iotdata_node_down_station_t *const st) {
    int best = 0;
    for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++) {
        if (st->slot[j].hash == 0u)
            return &st->slot[j];
        if ((int32_t)(st->slot[j].arrived_ms - st->slot[best].arrived_ms) < 0)
            best = j;
    }
    ds->stat_evicted_slot++;
    _iotdata_node_down_slot_clear(ds, &st->slot[best]);
    return &st->slot[best];
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * A down frame arrived. Hash it; a hash we already hold for that target is a copy of our own flood
 * coming back, so throw it and say nothing. Otherwise record it and tell the caller to rebroadcast.
 *
 * Whether the BUFFER is kept is the only conditional part, and both of the cases that decline it
 * are cases where holding it could not help: a station we have never heard announce a window is
 * one we cannot deliver to at all, and a station whose window is open right now with room for the
 * frame has just been delivered to by the rebroadcast itself. A broadcast is never presumed
 * delivered that way -- there is no window for the broadcast id.
 */
static inline iotdata_node_down_ev_t iotdata_node_down_offer_topic(iotdata_node_down_t *const ds, const uint16_t target, const uint8_t *const buf, const size_t len, const buffer_handle_t frame, const uint32_t bps, const uint32_t topic,
                                                                   const uint32_t now_ms) {

    const uint32_t hash = iotdata_node_down_hash(buf, len);
    iotdata_node_down_station_t *st = iotdata_node_down_station_find(ds, target);
    if (st != NULL)
        for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++)
            if (st->slot[j].hash == hash) {
                ds->stat_dup++;
                return IOTDATA_NODE_DOWN_DUP;
            }

    if (st == NULL)
        st = _iotdata_node_down_station_obtain(ds, target);

    bool keep = buffer_valid(ds->pool, frame) && len > 0;
    if (keep && target != IOTDATA_STATION_BROADCAST) {
        const uint32_t remaining = iotdata_node_down_window_remaining_ms(st, now_ms);
        if (!st->window_seen)
            keep = false; /* unreachable from here: somebody else is its witness */
        else if (st->window_witnessed && remaining > 0u && iotdata_node_receive_fits_ms(len, bps, remaining))
            keep = false; /* we HEARD it open one, it is still open, and the rebroadcast fits inside
                             it -- so the transmission below is the delivery and a held copy would
                             be a second one. A COMPUTED window gets no such credit (I.7(b)): the
                             frame goes out AND is held, so if the sum was wrong the command still
                             arrives at the next advert instead of being lost to arithmetic. The
                             cost of being wrong the other way is one duplicate down frame, which
                             the receiver's own acted-window then throws. */
    }

    iotdata_node_down_slot_t *const sl = _iotdata_node_down_slot_obtain(ds, st);
    sl->hash = hash;
    sl->arrived_ms = now_ms;
    sl->topic = topic;
    sl->frame = keep ? buffer_ref(ds->pool, frame) : BUFFER_NONE;
    st->down_last_ms = now_ms;
    /*
     * THE BUFFER'S LENGTH IS SET FROM THE ONE WE WERE GIVEN, and that is this table's job rather
     * than politeness. A slot keeps no length of its own -- it keeps a handle -- so the delivery
     * path reads buffer_len() back out of the pool. That made the length TWO sources of truth: the
     * `len` handed in here, and whatever the caller had recorded on the handle.
     *
     * They disagreed, and it cost every held frame the gateway ever originated. node_send_down()
     * encoded into a pooled buffer, passed the length as this argument, and never called
     * buffer_set_len -- so the immediate transmission went out at the right size and the HELD copy
     * came back out at zero, was handed to the radio, refused for being empty, and marked
     * delivered. A command to a node that was not listening was silently dropped by the one
     * mechanism that exists to stop exactly that, and it went unnoticed because a relay floods the
     * same frame, holds it with a length its own receive path had set, and delivered it instead.
     *
     * Setting it here makes the two agree by construction: whoever fills a buffer may still record
     * the length (and should), but it can no longer be the only line that matters.
     */
    if (keep)
        buffer_set_len(ds->pool, frame, (uint16_t)len);

    if (keep)
        ds->stat_stored++;
    else
        ds->stat_tracked++;
    return keep ? IOTDATA_NODE_DOWN_STORED : IOTDATA_NODE_DOWN_TRACKED;
}

/* THE TOPIC OF ONE OUTGOING TLV, if it has one. A CONTENT value that parses as a MANIFEST is a
 * RE-STATEMENT of an object, so its topic is that object's id and every re-statement of it counts
 * against the same per-station allowance. Everything else returns 0: a command, a report or a
 * request is not a repeat of anything, and counting it would bound traffic that has no business
 * being bounded.
 *
 * A REVOCATION IS EXCLUDED DELIBERATELY. `EXPIRY_REVOKED` (0) is §3's "drop this, everybody", and
 * it has to arrive however often a node has already been told about that object -- the one message
 * a cap must never be allowed to swallow. It travels as a topicless frame and is therefore subject
 * only to the ordinary repeat suppression.
 *
 * NO DECODE: this takes the TLV's value, which is what an originator has in hand before it builds
 * a frame around it. A forwarder holding somebody else's frame has decoded it already and can read
 * the same value out of the decoder -- but see NOTES_CONTENT §16.2 before it tags one. */
static inline uint32_t iotdata_node_down_topic_of(const uint8_t type, const uint8_t *const val, const size_t vlen) {
    iotdata_content_manifest_t m;
    uint8_t kind = 0xFFu;
    if (type != (uint8_t)IOTDATA_NODE_TLV_CONTENT || val == NULL)
        return 0u;
    if (!iotdata_content_header_decode(val, vlen, &kind, NULL, NULL) || kind != (uint8_t)IOTDATA_CONTENT_MANIFEST)
        return 0u;
    if (!iotdata_content_manifest_decode(val, vlen, &m) || m.expiry_m == (uint16_t)IOTDATA_CONTENT_EXPIRY_REVOKED)
        return 0u;
    return m.id;
}

/* THE SAME, WITHOUT A TOPIC, which is what everything that is not an advertisement wants: a command
   or a report is not a re-statement of anything, so there is nothing to count it against and the
   dedup keys on the frame's own hash as it always has. Kept as the plain name because it is the
   common case and because every caller that does not care should not have to say so. */
static inline iotdata_node_down_ev_t iotdata_node_down_offer(iotdata_node_down_t *const ds, const uint16_t target, const uint8_t *const buf, const size_t len, const buffer_handle_t frame, const uint32_t bps, const uint32_t now_ms) {
    return iotdata_node_down_offer_topic(ds, target, buf, len, frame, bps, 0u, now_ms);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* ONE RECORD ANSWERS TWO QUESTIONS, AND THEY ARE LOOKED UP DIFFERENTLY -- which is the whole of
 * what this pair is for, and getting it wrong collapses one into the other:
 *
 *   "HAVE I GIVEN THIS STATION THIS FRAME?"  by HASH, and it is about TIME. A re-statement of an
 *   offer is a DIFFERENT frame, so it must not be suppressed by the last one's date: that is the
 *   whole point of re-stating something.
 *   "HOW OFTEN HAVE I TOLD IT ABOUT THIS THING?"  by TOPIC, and it is about COUNT. The topic
 *   outlives every frame that carries it, which is what lets a bound mean anything at all.
 *
 * Keying both on the topic was the first shape of this and it was wrong in a way the suite caught
 * at once: one statement went out and the next four were refused as repeats, because the record's
 * DATE was recent even though its frame was gone. A frame is suppressed by its own hash or by
 * nothing. */
static inline iotdata_node_down_sent_t *_iotdata_node_down_sent_by_hash(iotdata_node_down_station_t *const st, const uint32_t hash) {
    for (int k = 0; k < IOTDATA_NODE_DOWN_SENT_SLOTS; k++)
        if (hash != 0u && st->sent[k].hash == hash)
            return &st->sent[k];
    return NULL;
}
static inline iotdata_node_down_sent_t *_iotdata_node_down_sent_by_topic(iotdata_node_down_station_t *const st, const uint32_t topic) {
    for (int k = 0; k < IOTDATA_NODE_DOWN_SENT_SLOTS; k++)
        if (topic != 0u && st->sent[k].topic == topic)
            return &st->sent[k];
    return NULL;
}

/* HAS THIS STATION BEEN TOLD ABOUT THIS TOPIC AS OFTEN AS IT IS WILLING TO BE? Nothing to do with
   time: the count stands until an operator clears it or the record is reclaimed. A topicless frame
   is never capped -- a command is not a re-statement of anything. */
static inline bool _iotdata_node_down_told_enough(const iotdata_node_down_t *const ds, iotdata_node_down_station_t *const st, const uint32_t topic) {
    const uint8_t max = (st->told_max != 0u) ? st->told_max : ds->told_max;
    if (topic == 0u || max == 0u)
        return false;
    const iotdata_node_down_sent_t *const rec = _iotdata_node_down_sent_by_topic(st, topic);
    return rec != NULL && rec->count >= max;
}

static inline bool _iotdata_node_down_sent_recently(const iotdata_node_down_t *const ds, iotdata_node_down_station_t *const st, const uint32_t hash, const uint32_t now_ms) {
    const iotdata_node_down_sent_t *const rec = _iotdata_node_down_sent_by_hash(st, hash);
    if (rec != NULL)
        return !_iotdata_node_down_older(now_ms, rec->sent_ms, ds->repeat_ms);
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* RECORD THAT THIS STATION HAS BEEN GIVEN IT, and count it.
 *
 * THE EVICTION RULE IS WHAT MAKES IT SAFE TO KEEP A POLICY IN A CACHE, and it matters more than the
 * number of slots: oldest-first alone would let a fresh uncounted frame throw away a count that is
 * still bounding a campaign, and more slots would only have made that rarer and harder to
 * reproduce. So the order of preference is:
 *
 *   1  the record for this very topic or hash -- updating, not evicting
 *   2  an empty slot
 *   3  a record past `repeat_ms`, which has already stopped suppressing anything and whose count is
 *      therefore bounding a campaign nobody is still running
 *   4  a record with no count: a topicless frame, which is a repeat question rather than a policy
 *   5  and only then the oldest
 *
 * A COUNT IS NEVER CARRIED OVER to a different topic: whatever is evicted is cleared, because a
 * count that moved would read as "already told" about something this station has never heard. */
static inline void _iotdata_node_down_sent_record(const iotdata_node_down_t *const ds, iotdata_node_down_station_t *const st, const uint32_t hash, const uint32_t topic, const uint32_t now_ms) {
    /* THE TOPIC'S RECORD IF THERE IS ONE, so a new statement of a known thing updates the count it
       is bounded by rather than starting a second one beside it; otherwise the frame's own. */
    iotdata_node_down_sent_t *rec = (topic != 0u) ? _iotdata_node_down_sent_by_topic(st, topic) : _iotdata_node_down_sent_by_hash(st, hash);
    if (rec == NULL) {
        int best = -1, rank_best = 0;
        for (int k = 0; k < IOTDATA_NODE_DOWN_SENT_SLOTS; k++) {
            const iotdata_node_down_sent_t *const c = &st->sent[k];
            const int rank = (c->hash == 0u && c->topic == 0u) ? 4 : _iotdata_node_down_older(now_ms, c->sent_ms, ds->repeat_ms) ? 3 : (c->count == 0u) ? 2 : 1;
            if (best < 0 || rank > rank_best || (rank == rank_best && (int32_t)(c->sent_ms - st->sent[best].sent_ms) < 0)) {
                best = k;
                rank_best = rank;
            }
        }
        rec = &st->sent[best];
        *rec = (iotdata_node_down_sent_t){ 0 };
    }
    rec->hash = hash;
    rec->topic = topic;
    rec->sent_ms = now_ms;
    if (rec->count < 0xFFu)
        rec->count++;
}

/* START A TOPIC'S CAMPAIGN OVER, at every station: an operator asked for it to be said again, so
   nobody has been told about it yet as far as this table is concerned. The RECORDS are kept rather
   than cleared, because their dates are still suppressing repeats of the frames behind them -- it
   is the COUNT that goes. Returns how many stations were holding one. */
static inline uint8_t iotdata_node_down_topic_forget(iotdata_node_down_t *const ds, const uint32_t topic) {
    uint8_t n = 0;
    if (topic == 0u)
        return 0u;
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++)
        for (int k = 0; k < IOTDATA_NODE_DOWN_SENT_SLOTS; k++)
            if (ds->station[i].sent[k].topic == topic && ds->station[i].sent[k].count != 0u) {
                ds->station[i].sent[k].count = 0u;
                n++;
            }
    return n;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * A station announced a receive window. Record it, then hand back ONE frame to put on the air --
 * the oldest by arrival across that station's own slots and the broadcast slots, skipping any
 * broadcast it has already been given, and skipping anything that will not fit the window's
 * remaining time.
 *
 * The returned handle carries a reference THE CALLER OWNS: submit it and release it, exactly as
 * with tx_alloc. The table has already done its own bookkeeping -- a unicast frame is released
 * here and its hash kept, a broadcast frame is kept and this station recorded as having had it.
 */
static inline buffer_handle_t iotdata_node_down_window(iotdata_node_down_t *const ds, const uint16_t station, const iotdata_node_receive_t *const rx, const uint32_t bps, const uint32_t now_ms, size_t *const len_out) {

    if (station == IOTDATA_STATION_BROADCAST || station == 0u)
        return BUFFER_NONE; /* nobody transmits as either, so neither can announce */

    iotdata_node_down_station_t *const st = _iotdata_node_down_station_obtain(ds, station);
    st->window_seen = true;
    st->window_ms = (uint32_t)iotdata_node_receive_window_s(rx) * 1000u; /* the one conversion: seconds arrive, milliseconds are kept */
    /* THE STAMP IS WHEN THE WINDOW OPENS, not when we heard about it. A stated DELAY_S puts that in
       the future, and iotdata_node_down_window_remaining_ms() then answers 0 until it arrives, so a
       frame is HELD instead of being transmitted at a node that is not listening yet.
       THE OTHER HALF -- waking at that instant to send, rather than only on the next snoop -- is
       FUTURE IMPLEMENTATION (NOTES_NODE §3.1) and is the valuable half: it is what makes a
       once-a-day sensor commandable without a wake it did not need. Until it exists a delayed
       window costs a delivery rather than earning one, which is the safe direction to be wrong in
       and the reason no producer states a delay yet. */
    st->window_at_ms = now_ms + iotdata_node_receive_delay_s(rx) * 1000u;
    /* AND WHETHER THAT INSTANT IS A WITNESSED ONE -- see the field's own note. A delay of zero is
       the station saying it is listening as we hear it; anything else is a countdown we are keeping
       on its behalf. Assigned rather than OR-ed, so a station that stated "now" and later states a
       delay is believed about the delay. */
    st->window_witnessed = (iotdata_node_receive_delay_s(rx) == 0u);
    /* STORED VERBATIM, and 0 when the station said nothing -- which is "anything" and is what a
       reader of an absent key already concludes, so there is no has_kinds to keep beside it. */
    st->window_kinds = rx->has_kinds ? rx->kinds : (uint16_t)IOTDATA_CONTENT_KINDS_ANY;

    if (!iotdata_node_receive_accepts(rx, IOTDATA_NODE_DOWN_ASSUMED_TYPE))
        return BUFFER_NONE;

    /* Oldest first, across both sources, taking the first that fits: a frame too big for what is
       left of the window must not block a smaller one behind it.
     *
     * SET ASIDE, NOT ALTERED. A candidate that does not fit is masked off for THIS CALL ONLY, which
       is the only way the search can terminate: it was previously excluded by making the frame look
       newly arrived (and a broadcast, by recording it as sent). Neither actually removed it from
       candidacy -- a lone frame too big for the window was picked, re-stamped and picked again,
       forever -- and both lied about the queue afterwards: a frame that did not fit lost its place
       in arrival order, and a broadcast that did not fit went unsent for a whole repeat interval.
       Nothing here mutates now, so what did not fit this window keeps its place for the next.
     *
     * ONE FLAG PER SLOT, not a bitmask. A uint32_t bitmask was the first shape of this and it was
       wrong: IOTDATA_NODE_DOWN_SLOTS is the application's, and the gateway sets it to 128 --
       so a mask silently addresses only the first 32 of them and the search stops terminating
       again for anything above that. Sized off the macro, it cannot be outgrown. */
    bool aside_station[IOTDATA_NODE_DOWN_SLOTS] = { false }, aside_bcast[IOTDATA_NODE_DOWN_SLOTS] = { false };
    for (;;) {
        iotdata_node_down_station_t *from = NULL;
        iotdata_node_down_slot_t *best = NULL;
        int best_j = -1;
        for (int pass = 0; pass < 2; pass++) {
            iotdata_node_down_station_t *const src = (pass == 0) ? st : &ds->station[0];
            const bool *const aside = (pass == 0) ? aside_station : aside_bcast;
            for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++) {
                iotdata_node_down_slot_t *const sl = &src->slot[j];
                if (sl->frame != BUFFER_NONE && !aside[j])
                    /* A BROADCAST IS SKIPPED FOR TWO REASONS NOW: this station has had this very
                       frame recently, or it has been told about this TOPIC as often as it is
                       willing to be. The second is not about time and does not clear by waiting --
                       only an operator asking again clears it, which is what makes it a bound on a
                       battery rather than a slower cadence. */
                    if (!(pass == 1 && (_iotdata_node_down_sent_recently(ds, st, sl->hash, now_ms) || _iotdata_node_down_told_enough(ds, st, sl->topic))))
                        if (best == NULL || (int32_t)(sl->arrived_ms - best->arrived_ms) < 0) {
                            best = sl;
                            best_j = j;
                            from = src;
                        }
            }
        }
        if (best == NULL)
            return BUFFER_NONE; /* nothing left that fits -- including a window that has not opened yet */

        const size_t len = buffer_len(ds->pool, best->frame);
        if (iotdata_node_receive_fits_ms(len, bps, iotdata_node_down_window_remaining_ms(st, now_ms))) {
            const buffer_handle_t out = buffer_ref(ds->pool, best->frame);
            if (len_out != NULL)
                *len_out = len;
            if (from == &ds->station[0]) {
                _iotdata_node_down_sent_record(ds, st, best->hash, best->topic, now_ms); /* kept: other stations still want it */
                ds->stat_delivered_bcast++;
            } else {
                _iotdata_node_down_slot_release(ds, best); /* sent once; the hash stays behind */
                ds->stat_delivered++;
            }
            return out;
        } else {
            if (from == &ds->station[0])
                aside_bcast[best_j] = true;
            else
                aside_station[best_j] = true;
        }
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * Expiry, driven from the caller's loop. Nothing here expires on its own, so a table that is never
 * ticked never lets anything go. Returns how many slots were discarded.
 */
static inline int iotdata_node_down_tick(iotdata_node_down_t *const ds, const uint32_t now_ms) {

    if (ds->scan_ms != 0u && ds->scan_last_ms != 0u && (uint32_t)(now_ms - ds->scan_last_ms) < ds->scan_ms)
        return 0;
    ds->scan_last_ms = (now_ms == 0u) ? 1u : now_ms;

    int expired = 0;
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++) {
        iotdata_node_down_station_t *const st = &ds->station[i];
        if (st->station != 0u) {
            const uint32_t ttl_ms = iotdata_node_down_ttl_of(ds, st);
            bool empty = true;
            for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++)
                if (st->slot[j].hash != 0u) {
                    if (_iotdata_node_down_older(now_ms, st->slot[j].arrived_ms, ttl_ms)) {
                        _iotdata_node_down_slot_clear(ds, &st->slot[j]);
                        ds->stat_expired++;
                        expired++;
                    } else
                        empty = false;
                }
            /* the record of having given a broadcast to this station expires too, and THAT is what
            makes the broadcast eligible again: the cyclic resend, explicit half */
            for (int k = 0; k < IOTDATA_NODE_DOWN_SENT_SLOTS; k++)
                if (st->sent[k].hash != 0u && _iotdata_node_down_older(now_ms, st->sent[k].sent_ms, ds->repeat_ms))
                    st->sent[k].hash = 0u;
            /* an entry with nothing held and nothing known is not worth an entry; a window we have
            snooped IS worth keeping, since it is what makes the station deliverable at all */
            if (empty && !st->window_seen && i != 0) {
                st->station = 0u;
                ds->count--;
            }
        }
    }
    return expired;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_down_clear(iotdata_node_down_t *const ds) {
    int n = 0;
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++) {
        for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++)
            if (ds->station[i].slot[j].hash != 0u) {
                _iotdata_node_down_slot_clear(ds, &ds->station[i].slot[j]);
                n++;
            }
        for (int k = 0; k < IOTDATA_NODE_DOWN_SENT_SLOTS; k++)
            ds->station[i].sent[k].hash = 0u;
        if (i != 0)
            ds->station[i].station = 0u;
    }
    ds->count = 1;
    return n;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* For a report that wants to show what is held for a station it is already printing. */
static inline int iotdata_node_down_station_count(const iotdata_node_down_t *const ds, const uint16_t station, int *const out_tracked) {
    int held = 0, tracked = 0;
    /* its own scan rather than the finder: a const table cannot hand back a mutable entry */
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++) {
        const iotdata_node_down_station_t *const st = &ds->station[i];
        if (st->station == station) {
            for (int j = 0; j < IOTDATA_NODE_DOWN_SLOTS; j++)
                if (st->slot[j].hash != 0u) {
                    tracked++;
                    if (st->slot[j].frame != BUFFER_NONE)
                        held++;
                }
            break;
        }
    }
    if (out_tracked != NULL)
        *out_tracked = tracked;
    return held;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* The window this station last advertised, or 0 if we have never snooped one -- which is the same
   question as "can we deliver to it at all". Const, so a report can ask. */
static inline uint32_t iotdata_node_down_station_window_ms(const iotdata_node_down_t *const ds, const uint16_t station) {
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++)
        if (ds->station[i].station == station)
            return ds->station[i].window_seen ? ds->station[i].window_ms : 0u;
    return 0u;
}

/* WHAT THAT STATION'S WINDOW IS FOR -- the kind mask it last advertised, 0 if it has never stated
 * one or has never been heard at all, which both mean "anything".
 *
 * THIS IS THE SURFACE THE TRANSFER WORK WILL USE, and it has no caller yet (U2, deliberately). Two
 * acts are waiting on it, and neither is built:
 *
 *   THE SENDER WITHHOLDS. Before a gateway or relay puts a MANIFEST or a CONTENT frame into a
 *   station's window, it asks whether that station accepts the object's KIND -- and if not, keeps
 *   it for a window that does. That is where the airtime is saved: a sleepy sensor stops being
 *   handed a firmware offer it was always going to ignore, and stops paying a wake to process it.
 *
 *   THE RECEIVER SCREENS. A node drops content outside its own mask on arrival. Belt and braces,
 *   because the mask is ADVISORY: a sender that ignores it is wasteful, not wrong, and the
 *   application was always the one deciding what it actually does.
 *
 * BOTH WANT AN OBJECT'S KIND ON THE WIRE, which MANIFEST does not carry yet -- its `encoding`
 * nibble says what the bytes are WRAPPED in, not what they are FOR. That is the first thing the
 * transfer step owes this mask, and it is noted in NOTES_CONTENT. */
static inline uint16_t iotdata_node_down_station_window_kinds(const iotdata_node_down_t *const ds, const uint16_t station) {
    for (int i = 0; i < IOTDATA_NODE_DOWN_STATIONS; i++)
        if (ds->station[i].station == station)
            return ds->station[i].window_seen ? ds->station[i].window_kinds : (uint16_t)IOTDATA_CONTENT_KINDS_ANY;
    return (uint16_t)IOTDATA_CONTENT_KINDS_ANY;
}

/* And the question a sender will actually ask, in the form it will ask it. An unheard station, or
   one that stated nothing, accepts anything -- so a holder that knows nothing behaves exactly as it
   does today, which is what makes this safe to land before anything consults it. */
static inline bool iotdata_node_down_station_accepts_kind(const iotdata_node_down_t *const ds, const uint16_t station, const uint8_t kind) {
    const uint16_t kinds = iotdata_node_down_station_window_kinds(ds, station);
    return kinds == (uint16_t)IOTDATA_CONTENT_KINDS_ANY || (kinds & IOTDATA_CONTENT_KIND_BIT(kind)) != 0u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_DOWN_H */
