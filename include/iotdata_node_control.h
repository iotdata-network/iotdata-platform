#ifndef IOTDATA_NODE_CONTROL_H
#define IOTDATA_NODE_CONTROL_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_control.h - driving a node: the command vocabulary, its packaging, and the
// translation to and from whatever medium the operator is using.
//
// A TABLE, so a medium is a thin adapter. Each medium fills an iotdata_node_control_args_t from
// whatever it has -- JSON members here, argv on a console later -- and the packaging is shared.
// Adding a medium should not touch the vocabulary, and adding a command should not touch a medium.
//
// ONE VOCABULARY, TWO TLVS (2026-11-27). A word in the table below is either a QUESTION or a
// COMMAND, and since the split those travel as two types: REQUEST (0x0A) and CONTROL (0x03). The
// `key` field says which, iotdata_node_control_tlv() turns that into the type, and a medium asks
// IT rather than assuming -- which is the whole seam, because every medium that hardcoded CONTROL
// had to be found once and must not be guessable again. The split's reason is in iotdata_node.h's
// System TLV types block: REQUEST pairs with SETTINGS and is the platform's, CONTROL pairs with
// CONFIG and is the application's.
//
// A NODE PLUGS IN ITS OWN. iotdata_node_control_init() registers commands specific to one device (a
// TSA's "calibrate", say). The built-ins are searched FIRST, so an application cannot quietly
// shadow `boot` or `stat` and leave an operator holding a word that means something else here.
//
// AND NOTHING IN THE TREE CALLS IT, which was raised as I.20 (2026-12-06) with "probably delete it"
// as the leaning. Kept deliberately on 2026-12-07, because the hook is right and what was missing
// was this paragraph. A device DOES get to name its own verb; the reason none has is that a name
// has to be known by whoever TYPES it, and that is three places rather than one:
//
//   1. the DEVICE, so its own console resolves the word (`iotdata_node_control_init` here);
//   2. the GATEWAY's C resolver, which is this same table in that binary -- so the same call again,
//      in a build that has no business knowing a particular device's private keys;
//   3. the control tool's JS table, a second vocabulary entirely, which `control/ make check`
//      guards against drift and cannot invent an entry for a word it has never heard of.
//
// Which is why `ctrl-send <key>=<hex>` exists and is the road every application command takes
// today: a key and some bytes need no vocabulary anywhere, exactly as `conf-set` writes rows the
// gateway has no table for. The NAME is worth its three registrations only for a verb an operator
// types often enough to resent spelling in hex -- so the hook is for a device that has earned one,
// not the default way to add a command. `_APP(key)` below is how such an entry is written, and it
// has no user for the same reason this function has none.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* How many stations one request may name. Bounded because each becomes its own DOWN frame in the
   gateway's staging queue: a request that would outrun that queue is refused whole, rather than
   half-delivered with no way to say which half. */
#ifndef IOTDATA_NODE_CONTROL_TARGETS_MAX
#define IOTDATA_NODE_CONTROL_TARGETS_MAX 8
#endif

/* How many content objects one request may name -- the CONTENT selection's set (§15). Bounded here
   and NOT in the wire codec, which walks the ids where they lie and so needs no maximum at all:
   this is the bound on the ARGS STRUCT, which is a fixed-size thing a console fills from argv. The
   same number as the targets above, for the same human reason rather than any wire one -- a set
   somebody types is a handful, and the question with no ids is what asking about more of them is
   for. Naming more than fit is REFUSED, never truncated: a silently shortened selection answers a
   different question from the one that was asked, and answers it in the affirmative. */
#ifndef IOTDATA_NODE_CONTROL_CONTENTS_MAX
#define IOTDATA_NODE_CONTROL_CONTENTS_MAX 8
#endif

/* How many KEYS one request may name -- the selection every kvr subject takes (iotdata_node.h, "A
   SELECTION IS A LIST OF KEYS"). Sixteen, and DELIBERATELY NOT IOTDATA_NODE_SELECT_KEYS_MAX, which
   it WAS until the rule encoding became a key WINDOW (2026-11-26). The two bounds have different
   reasons: a RULE's is the width of one fixed field in a persisted record, a REQUEST's is the
   frame. Aliasing them meant the day the rule field changed shape every request silently halved,
   which is backwards -- a request must be able to say BY HAND more than a rule can say by window,
   never the same. Naming more than fit is REFUSED rather than truncated, for the reason the
   contents bound gives: a shortened selection answers a different question in the affirmative. */
/* How many CONFIG ROWS one request may name. CONFIG's addressing unit is a twelve-bit ROW ID in two
   bytes, not an 8-bit key -- it is not a kvr at all -- so this is its own bound and its own array.
   Eight, the same human number the contents bound is, and for the same reason: a request naming
   more rows than this wants the whole table. */
#ifndef IOTDATA_NODE_CONTROL_CONFIGS_MAX
#define IOTDATA_NODE_CONTROL_CONFIGS_MAX 8
#endif

#ifndef IOTDATA_NODE_CONTROL_KEYS_MAX
#define IOTDATA_NODE_CONTROL_KEYS_MAX 16
#endif

/* How long a key NAME this struct will echo back when it was not one. The longest the key tables
   carry today is "content_chunks_wanted" at 21, so this holds the whole of a real name and clips
   only a typed word longer than any real one -- which is already an answer. */
#ifndef IOTDATA_NODE_CONTROL_KEY_NAME_MAX
#define IOTDATA_NODE_CONTROL_KEY_NAME_MAX 24
#endif

/*
 * THE MQTT MANAGEMENT CHANNEL. Requests arrive on one flat topic; everything a station has to say
 * goes out under a subtree, at <prefix>/manage/from/<station>, keyed the same way the telemetry
 * topics are. So `manage/from/#` is the whole fleet and `manage/from/F1B` is one node, without a
 * client having to filter either.
 *
 * REQUESTS STAY FLAT. The gateway subscribes to them and wants all of them, the target is already
 * in the payload, and putting it in the topic as well would be a second source of truth for the
 * same fact. The two directions stay in disjoint subtrees, so neither wildcard catches the other.
 */
#define IOTDATA_NODE_MQTT_MANAGE_TOPIC_REQ  "/manage/req"
#define IOTDATA_NODE_MQTT_MANAGE_TOPIC_FROM "/manage/from"

/*
 * TELEMETRY, under its own category for the same reason: <prefix>/variant/<name>/<station>.
 *
 * THE FIRST SEGMENT AFTER THE PREFIX IS ALWAYS A CATEGORY -- `manage`, `stats`, `variant` -- and
 * never a payload kind. It used to be <prefix>/<variant name>/<station>, which put `weather_station`
 * at the same level as `manage`: a reader could not tell structurally whether a segment named a
 * kind of thing or one particular variant, "all telemetry" meant "everything except the two
 * categories I happen to know about", and a variant named like a category would have collided.
 * One level down, `variant/#` is every reading and `variant/snow_depth/#` is one kind of them.
 */
#define IOTDATA_NODE_MQTT_VARIANT_TOPIC     "/variant"

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* What a command does with the request's arguments. The kind is a property of the COMMAND, not of
   the medium, which is what lets one table serve all of them. */
typedef enum {
    IOTDATA_NODE_CONTROL_ARG_NONE,              /* a flag: the key present, no value */
    IOTDATA_NODE_CONTROL_ARG_FIXED,             /* a u8 the command itself fixes (enable = 1, disable = 0) */
    IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS,      /* a u8 from "scope", read as STATUS_SCOPE_* (which groups) */
    IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS_KEYS, /* { u8 scope, u8 key ... } -- STATUS's groups, then fields within them */
    IOTDATA_NODE_CONTROL_ARG_SCOPE_CONFIG_IDS,  /* { u8 scope, u16 id ... } -- CONFIG's all/written, then rows by id */
    IOTDATA_NODE_CONTROL_ARG_SCOPE_CONTENT,     /* { u8 scope, u24 id ... } -- CONTENT's scope, and optionally a set of objects */
    IOTDATA_NODE_CONTROL_ARG_KEYS,              /* { u8 key ... } -- the subject's own keys, by name; none means every key */
    IOTDATA_NODE_CONTROL_ARG_STATION,           /* { u16 station, u8 action } -- the action fixed by the command */
    IOTDATA_NODE_CONTROL_ARG_STATION_ACTION,    /* { u16 station, u8 action } -- the action named in the request */
    IOTDATA_NODE_CONTROL_ARG_REPORTS,           /* not one key: every report that can be asked for */
    IOTDATA_NODE_CONTROL_ARG_CONTENT,           /* u24 content id -- §4's width, which is not a station's */
    IOTDATA_NODE_CONTROL_ARG_CONTENT_AUDIENCE,  /* { u24 content id, u16 station } -- who an offer is for */
    IOTDATA_NODE_CONTROL_ARG_MANIFEST,          /* a whole offer: see the note by ARG_MANIFEST below */
} iotdata_node_control_arg_t;

/* How long a name a MANIFEST command may carry. It is NOT the row's bound: a node truncates to
   whatever its own IOTDATA_NODE_CONTENT_NAME_MAX is, which this header cannot see because it is
   read before the content module. Wider than the 32 bytes §3 recommends, so that typing a longer
   one is the node's decision to shorten rather than this layer's to refuse. */
#ifndef IOTDATA_NODE_CONTROL_CONTENT_NAME_MAX
#define IOTDATA_NODE_CONTROL_CONTENT_NAME_MAX 48
#endif

/*
 * THE WIDEST kvr iotdata_node_control_build() CAN PRODUCE, so a medium sizes its buffer from the
 * vocabulary instead of counting the current widest command by hand.
 *
 * HAND-COUNTED BOUNDS HERE HAVE NOW GONE STALE TWICE. At UPDATE_ENTRY_SIZE+2 every
 * `* update <station> <action>` typed at a device console overflowed by two and answered "cannot
 * build"; the fix was +4 and a comment explaining the arithmetic. Then MANIFEST arrived -- nine
 * fixed bytes and a name -- and overflowed the same buffer by twenty, so `content manifest` worked
 * over MQTT and said "cannot build" at a console. The gateway's own buffer was a flat 32 and was
 * one character of name away from the same failure. Every time, the number lived in an application
 * and a change to THIS table quietly outgrew it.
 *
 * Two shapes compete for the maximum: ONE PAIR carrying the widest argument, which is a manifest;
 * and REPORTS, which is not one pair but one per reportable type.
 */
/* EACH SHAPE LOST ITS SUBJECT BYTE (2026-11-27): the subject is the kvr KEY, which every shape was
   already paying 2u for, so each of these three is one byte narrower than it was. */
#define _IOTDATA_NODE_CONTROL_PAIR_MAX          (2u + 1u + 9u + IOTDATA_NODE_CONTROL_CONTENT_NAME_MAX + 1u) /* key(=subject), vlen, action, the fixed fields, the name, its NUL */
#define _IOTDATA_NODE_CONTROL_KEYS_MAX          (2u + IOTDATA_NODE_CONTROL_KEYS_MAX)                        /* key(=subject), vlen, one byte per key asked for */
#define _IOTDATA_NODE_CONTROL_REPORTS_MAX       (2u * IOTDATA_NODE_TLV_SYSTEM_COUNT)                        /* key(=subject), vlen -- once per reportable type, no value */
/* REPORTS grows with the system type space, which the REQUEST split moved -- so the fold below is
   what kept this number right without an edit, exactly as its own note said it would. */
/* THE WIDEST OF THE THREE SHAPES, written as a fold rather than as the one that happens to win
   today -- which is the whole lesson of the two staleness stories above: the manifest leads now,
   the key list is a third shape, and whichever grows next does so without an edit here. */
#define _IOTDATA_NODE_CONTROL_MAX2              ((_IOTDATA_NODE_CONTROL_PAIR_MAX > _IOTDATA_NODE_CONTROL_KEYS_MAX) ? _IOTDATA_NODE_CONTROL_PAIR_MAX : _IOTDATA_NODE_CONTROL_KEYS_MAX)
#define IOTDATA_NODE_CONTROL_BUILD_MAX          ((_IOTDATA_NODE_CONTROL_MAX2 > _IOTDATA_NODE_CONTROL_REPORTS_MAX) ? _IOTDATA_NODE_CONTROL_MAX2 : _IOTDATA_NODE_CONTROL_REPORTS_MAX)

#define IOTDATA_NODE_CONTROL_SCOPE_FROM_REQUEST 0xFF

typedef struct {
    const char *name;
    /* WHICH TLV THIS WORD TRAVELS AS -- REQUEST for a question, CONTROL for a verb, and nothing
       else. It was the kvr KEY until 2026-11-27, when the subject became the key: the field that
       said "which half" was then carrying a constant onto the wire, so it says only which half and
       stays here. Set by _REQ / _CMD and read by iotdata_node_control_tlv(). */
    uint8_t tlv;
    uint8_t subject; /* a TLV type, or NODE / MESH -- and the kvr KEY of the built entry */
    uint8_t action;  /* only meaningful when the subject is a SUBSYSTEM (>= 0x40) */
    iotdata_node_control_arg_t arg;
    uint8_t fixed; /* FIXED: the value. STATION: the action. SCOPE: an override, or FROM_REQUEST. */
} iotdata_node_control_command_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHICH TLV THIS WORD TRAVELS AS, which is the one question every medium used to answer for itself
   by assuming CONTROL. A question is a REQUEST and a verb is a CONTROL; there is no third answer,
   and an application's own command is a verb by construction (it registers with _CMD). ASKED rather
   than derived at each site, so the next medium cannot get it wrong and the next type -- if the
   pairs ever grow a third -- changes one function.
   IT IS NOW A FIELD READ rather than a derivation from the kvr key, because since the subject
   became the key there is no key to derive it from: `tlv' is the axis and `subject' is the wire.
   The seam stays a function anyway -- every medium already calls it, and a field that every caller
   reaches through one accessor is a field that can change again without a sweep.
   GUARDED AND NOT ASSERTED, because this module guards: it is one of the twelve still on that style
   and the context-pointer rule was settled as closed for the modules it reached, not as a sweep. A
   NULL command answers IOTDATA_NODE_TLV_NONE, which is not encodeable -- so the bug surfaces as a
   frame nobody will build rather than as a verb quietly becoming a question. */
static inline uint8_t iotdata_node_control_tlv(const iotdata_node_control_command_t *const c) {
    if (c == NULL)
        return (uint8_t)IOTDATA_NODE_TLV_NONE;
    return c->tlv;
}

/* WHAT A VALUE BEGINS WITH, now that the SUBJECT IS THE KEY and so is no longer in the value: a
   REPORT subject's begins with nothing at all and is its selection entire, a SUBSYSTEM's begins with
   the action. Whatever the argument kind adds, it adds after this -- so an argument-less request is a
   ZERO-LENGTH value, which is exactly what the inventory on the other side of the wire sends back. */
/* THE SUBJECT'S RANGE DECIDES, not the TLV, and that changed with the transport (2026-12-06). It
   used to ask `tlv == REQUEST`, which worked only while every verb travelled as CONTROL; both now
   travel as REQUEST, so the TLV no longer tells a question from a command and the SUBJECT does --
   which is what making the range load-bearing was for. A CONTROL entry is an application key and
   gets no action byte either: what its value begins with is the application's business. */
static inline uint8_t _iotdata_node_control_prefix(const iotdata_node_control_command_t *const c, uint8_t *const out) {
    if (c->tlv != (uint8_t)IOTDATA_NODE_TLV_REQUEST || iotdata_node_subject_has_selection(c->subject))
        return 0;
    out[0] = c->action;
    return 1;
}

/* Everything a command might need, however the medium expressed it. One struct rather than a
   parameter list, because the next medium fills the same fields from argv. */
typedef struct {
    /* Who it is for. `target` is simply the first of `targets`, so a request naming one station --
       which is most of them -- reads exactly as it always did. A LIST is the general case: the
       wire carries ONE 12-bit station per DOWN frame, so addressing several means the gateway
       emitting several frames, and that fan-out is the gateway's business rather than the
       requester's. Broadcast absorbs the rest: asking for "all, plus 0537" is asking for all. */
    uint16_t target; /* the node to drive; BROADCAST when unsaid */
    uint16_t targets[IOTDATA_NODE_CONTROL_TARGETS_MAX];
    uint8_t targets_count;
    bool targets_overflow; /* the request named more than fit: it must be refused, not truncated */
    uint16_t station;      /* the station a mesh command acts ON, which is not the target */
    uint8_t scope_status;  /* STATUS_SCOPE_* bits; 0 = every group */
    uint8_t scope_filter;  /* FILTER_SCOPE_*; ALL when unsaid */
    uint8_t scope_content; /* CONTENT_SCOPE_*; ITEMS when unsaid, which is the unqualified question */
    uint8_t action;        /* FILTERS_BLOCK / _ALLOW / _NONE */
    uint32_t content;      /* a content id: 24 bits, 0 when unsaid (and 0x000xxx is unaddressable) */
    /* AND THE SET, for the one argument kind that takes one: CONTENT's selection may name several
       objects (§15). `content` is simply the first of them, exactly as `target` is the first of
       `targets`, so every command that wants one id reads what it always read and this array is
       the general case. These are IDS, not bytes -- nothing here holds content. */
    uint32_t contents[IOTDATA_NODE_CONTROL_CONTENTS_MAX];
    uint8_t contents_count;
    bool contents_overflow; /* the request named more than fit: refused, not truncated */
    /* THE KEY SELECTION, for the subjects whose selection is a list of their own keys. These are
       KEY NUMBERS, already resolved from whatever words the medium used -- the resolution is
       iotdata_node_tlv_key_from_name() against the SUBJECT's table, so a word is checked against
       the one vocabulary that can contain it and `vers mesh` is refused rather than sent. Empty is
       the unqualified request, which is what every medium builds when nothing was named. */
    /* CONFIG's rows, by id. Its own array because its unit is two bytes wide -- see CONFIGS_MAX. */
    uint8_t scope_config;
    uint16_t configs[IOTDATA_NODE_CONTROL_CONFIGS_MAX];
    uint8_t configs_count;
    bool configs_overflow;
    uint8_t keys[IOTDATA_NODE_CONTROL_KEYS_MAX];
    uint8_t keys_count;
    bool keys_overflow; /* likewise refused, not truncated */
    /* THE FIRST WORD THAT WAS NOT A KEY, or empty. A word is kept rather than a flag because the
       operator's next question is always which one -- `vers serail` and `vers mesh` are a typo and
       a category error, and "one of your keys is wrong" answers neither. Empty means every word
       resolved, which is also what an unqualified request looks like. */
    char keys_unknown[IOTDATA_NODE_CONTROL_KEY_NAME_MAX + 1];
    /* THE SCOPE WORD THAT NO SUBJECT CLAIMS, or empty -- the same mechanism as keys_unknown above
     * and for the same reason, added 2026-12-03 when the keys axis turned out to have it and the
     * scope axis did not. A scope that resolves to nothing is INDISTINGUISHABLE FROM NONE, and
     * none means the subject's DEFAULT: so a dropped scope word does not narrow an answer, it
     * WIDENS it, and `stat node,sideways` came back as the default three groups. Named rather than
     * flagged because the operator's next question is which word. */
    char scope_unknown[IOTDATA_NODE_CONTROL_KEY_NAME_MAX + 1];
    /* A MANIFEST's fields, and they are exactly the ones the bytes cannot say: a node authoring an
       entry reads the size and the gross hash out of its own store, so there is nothing here that
       could be mistyped into a wrong offer. INDEFINITE is the default expiry rather than zero
       because zero is §3's revocation sentinel -- an omitted expiry must not withdraw the thing it
       was meant to offer -- and because an offer standing until it is replaced is the common case. */
    uint8_t content_encoding;  /* content-type:4 | compression:4 */
    uint16_t content_expiry_m; /* minutes from receipt; INDEFINITE when unsaid */
    /* u24, the block-hash stream. NO DEFAULT WORTH THE NAME: every layer below takes any value,
       and the two places a person states an offer -- this header's argv parser and the control
       tool -- refuse to build the command without one. See ARG_MANIFEST's parser. */
    uint32_t content_sig;
    char content_name[IOTDATA_NODE_CONTROL_CONTENT_NAME_MAX + 1];
} iotdata_node_control_args_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// WHAT HAPPENED TO IT
//
// THREE ANSWERS, NOT TWO. An app's control handler used to return a bool, and a bool cannot tell
// "I have never heard of this" apart from "I know exactly what you mean and I am not doing it".
// Both came back false, were counted unknown, and the console said "not implemented here" -- so a
// `node rollback` on a node with no fallback image read as though the firmware had been built
// without the feature, which is the one reading that sends an operator off to check build flags.
//
// The other direction was worse, because it was silent. A handler that wanted the refusal to count
// as SERVICED returned true instead -- the relay's cart command does, with CART_ENABLE off -- and
// then the console said "ok" for a command that did nothing at all. Two outcomes, three meanings,
// and every site picking which lie it preferred.
//
// REFUSED IS A SUCCESSFUL DELIVERY. It says the node has the verb, understood the request, and
// declined on a condition it can name: there is no fallback slot, the feature is configured off,
// the store is not mounted. That is an answer to the operator and not a fault, so it is counted
// apart from both -- a run of refusals is a node that needs its configuration looked at, a run of
// unknowns is a manager talking to the wrong kind of node, and the two want different fixing.
//
// THE REASON IS LOCAL, AND SO, FOR NOW, IS THE WHOLE ANSWER. A handler may set `*reason` to a
// short literal; it reaches the console in front of the node and the log line, and nothing else.
// A command arriving over the air is NOT acknowledged at all -- there is no reply TLV for one, and
// these counters are read by the console and by nothing that leaves the node. So a manager that
// pushes a command to a remote node still cannot tell serviced from refused from unknown, and this
// change does not pretend to fix that: it makes the three distinguishable AT the node, and leaves
// the counters true for whoever surfaces them. See the control-acknowledgement item in
// iotdata-specs/NOTES_ISSUES.md, which is a protocol decision and not a patch.
// -----------------------------------------------------------------------------------------------------------------------------------------

typedef enum {
    /* 0, so a zeroed result and an older handler's `false` both still mean unknown */
    IOTDATA_NODE_CONTROL_RESULT_UNKNOWN = 0,
    IOTDATA_NODE_CONTROL_RESULT_DONE = 1,    /* 1, so an older handler's `true` still means done */
    IOTDATA_NODE_CONTROL_RESULT_REFUSED = 2, /* mine, understood, and deliberately not done */
} iotdata_node_control_result_t;

/* For a module whose own API still answers the narrower question "was it mine?" with a bool -- the
   recorder's does, and has no refusal to express, because a build with no recorder registers no
   handler at all and is honestly unknown. Spelled out rather than left to an implicit conversion,
   which -Wconversion is right to be suspicious of. */
static inline iotdata_node_control_result_t iotdata_node_control_result_of(const bool claimed) {
    return claimed ? IOTDATA_NODE_CONTROL_RESULT_DONE : IOTDATA_NODE_CONTROL_RESULT_UNKNOWN;
}

/* For a console, a log line, or an MQTT answer: the outcome in the words an operator wants, which
   is why "refused" is not spelled "failed". Nothing failed. */
static inline const char *iotdata_node_control_result_name(const iotdata_node_control_result_t r) {
    switch (r) {
    case IOTDATA_NODE_CONTROL_RESULT_DONE:
        return "ok";
    case IOTDATA_NODE_CONTROL_RESULT_REFUSED:
        return "refused";
    default:
        return "not implemented here";
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE VOCABULARY
// -----------------------------------------------------------------------------------------------------------------------------------------

/* --- CONTROL'S KEY REGISTRY: THE PLATFORM'S OPTIONAL FEATURES ----------------------------------
 *
 * THE RULE (Matt, 2026-12-08): the platform may go on adding arbitrary OPTIONAL features, as long
 * as it keeps their keys BELOW 0x80 and non-clashing; an application just includes them, for its
 * config and its control, and does as it pleases with 0x80 and up. So CONTROL's key space has two
 * halves, owned by different people:
 *
 *   0x00..0x7F   THE PLATFORM'S, allocated in the table below and nowhere else. A feature whose
 *                mechanism the platform ships -- a driver, a set of named CONFIG rows -- gets its
 *                verb's key here too, so every application including the feature sends the SAME
 *                byte and an operator's `ctrl-send` means one thing across the fleet.
 *   0x80..0xFF   THE APPLICATION'S OWN, for a verb no other implementation could be expected to
 *                have. Never allocated here; the platform never looks inside its value.
 *
 * NOTE THE KEY SPACE IS CONTROL'S ALONE. `_REQ`/`_CMD` put their subject in the same field but
 * travel as REQUEST, so these numbers never meet RECEIVE's 0x00 or VERSION's 0x01 on the wire --
 * the TLV type is what separates them, which is what the 2026-11-27 split bought.
 *
 * ONE TABLE, THREE READERS, which is the point: the band assertion, the membership test and the
 * registration guard all expand from this list, so adding a feature is one line and cannot leave a
 * check behind. (A number per feature header could not do the one thing that matters -- notice a
 * COLLISION -- because no feature can see the others.)
 *
 * BOTH ENTRIES KEEP THE NUMBERS THEY ALREADY HAD, deliberately. Both were declared in the relay as
 * app-private keys (RELAY_CONTROL_MEASURE 0x00, RELAY_CONTROL_CART 0x01) and both are platform
 * features by the rule above: cart's driver and its eleven named CONFIG rows are the platform's,
 * and measure's argument is an IOTDATA_NODE_SENSOR_MASK_*, also the platform's. Allocating them at
 * their existing values makes this a DECLARATION MOVE WITH NO WIRE CHANGE -- nothing reflashes to
 * keep talking, and `ctrl-send 0x00=01` means today what it meant yesterday. */
#define IOTDATA_NODE_CONTROL_PLATFORM_KEYS(X) \
    X(MEASURE, 0x00, "[mask:u8] of IOTDATA_NODE_SENSOR_MASK_*, 0 or absent = all") \
    X(CART, 0x01, "[u8] 0 = close, 1 = open the availability window")

#define _IOTDATA_NODE_CONTROL_KEY_ENUM(name, value, doc) IOTDATA_NODE_CONTROL_KEY_##name = (value),
enum {
    IOTDATA_NODE_CONTROL_PLATFORM_KEYS(_IOTDATA_NODE_CONTROL_KEY_ENUM)
};

/* THE PLATFORM'S HALF IS THE PLATFORM'S: an allocation at 0x80 or above would be handing out a
   number the platform does not own. Generated per entry, so a new line is checked by existing. */
#define _IOTDATA_NODE_CONTROL_KEY_BAND(name, value, doc) _Static_assert((value) < IOTDATA_NODE_SUBJECT_PROPRIETARY, "a platform CONTROL key must be below 0x80 -- that band is the application's own");
IOTDATA_NODE_CONTROL_PLATFORM_KEYS(_IOTDATA_NODE_CONTROL_KEY_BAND)

/* IS THIS KEY ONE THE PLATFORM HANDED OUT? Derived from the table, never a second list of numbers
   -- a mask or a copy here is the shape that drifts (I.10, four times over). */
static inline bool iotdata_node_control_key_is_platform(const uint8_t key) {
#define _IOTDATA_NODE_CONTROL_KEY_TEST(name, value, doc) \
    if (key == (uint8_t)(value)) \
        return true;
    IOTDATA_NODE_CONTROL_PLATFORM_KEYS(_IOTDATA_NODE_CONTROL_KEY_TEST)
#undef _IOTDATA_NODE_CONTROL_KEY_TEST
    return false;
}

static const iotdata_node_control_command_t iotdata_node_control_commands[] = {

/* Shorthands, so the table reads as a table rather than as a wall of prefixes. */
/* BOTH TRAVEL AS REQUEST SINCE 2026-12-06, and that is the second half of the migration: the first
   moved the verbs' SUBJECTS onto subsystems at 0x40 and up, and left them travelling in the CONTROL
   TLV, where the dispatch had always been. So CONTROL was still the verb channel and the claim that
   the application owned it was not yet true. Matt: *"we fully migrate control over to request."*
 *
 * WHAT TELLS THEM APART IS NOW THE SUBJECT'S OWN RANGE, which is exactly what the range was made
   load-bearing for: a key below 0x40 is a report subject and its value is a SELECTION, a key at 0x40
   or above is a subsystem and its value is [action][args]. One TLV, one key space, and the receiver
   needs no second type to know how to read a value.
 *
 * `_APP` IS THE APPLICATION'S, and it is the only thing in CONTROL now. Its key is the app's own
   and the platform never looks inside its value. */
#define _REQ(subject)         IOTDATA_NODE_TLV_REQUEST, (subject), 0
#define _CMD(subject, action) IOTDATA_NODE_TLV_REQUEST, (subject), (action)
#define _APP(key)             IOTDATA_NODE_TLV_CONTROL, (key), 0

    /* --- the system TLVs, one request each --------------------------------------------------
       RECEIVE is here now. Under the old scheme its derived key was 0x00, which REBOOT already
       had, so "when are you next reachable?" was a question the protocol could not ask. */
    { "recv", _REQ(IOTDATA_NODE_TLV_RECEIVE), IOTDATA_NODE_CONTROL_ARG_KEYS, 0 },
    /* VERSION TAKES A KEY LIST (2026-11-26): `vers` is the whole identity and `vers serial image`
       is two keys of it, which is the question this header's CONTROL section has promised since it
       was written ("Now it is [ VERSION ][ SERIAL ]") and nothing could ask. */
    { "vers", _REQ(IOTDATA_NODE_TLV_VERSION), IOTDATA_NODE_CONTROL_ARG_KEYS, 0 },
    { "vari", _REQ(IOTDATA_NODE_TLV_VARIANT), IOTDATA_NODE_CONTROL_ARG_KEYS, 0 },
    /* THE TWO HALVES OF THE OLD INVENTORY, which are now two subjects because they are two types.
       `ctrl` asked both and `ctrl request` / `ctrl control` picked one; after the split each type
       answers for itself and the selection that picked a half has nothing left to pick -- so
       `ctrl request` is now correctly refused ("'request' is not a control key") and `requ` is the
       question it used to be a way of asking. */
    { "ctrl", _REQ(IOTDATA_NODE_TLV_CONTROL), IOTDATA_NODE_CONTROL_ARG_KEYS, 0 },
    { "requ", _REQ(IOTDATA_NODE_TLV_REQUEST), IOTDATA_NODE_CONTROL_ARG_KEYS, 0 },
    { "stat", _REQ(IOTDATA_NODE_TLV_STATUS), IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS_KEYS, IOTDATA_NODE_CONTROL_SCOPE_FROM_REQUEST },
    { "conf", _REQ(IOTDATA_NODE_TLV_CONFIG), IOTDATA_NODE_CONTROL_ARG_SCOPE_CONFIG_IDS, 0 },
    { "diag", _REQ(IOTDATA_NODE_TLV_DIAGNOSTICS), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    { "cont", _REQ(IOTDATA_NODE_TLV_CONTENT), IOTDATA_NODE_CONTROL_ARG_SCOPE_CONTENT, IOTDATA_NODE_CONTROL_SCOPE_FROM_REQUEST },
    /* SETTINGS WAS MISSING FROM HERE, which meant the one TLV that configures the protocol could not
       be ASKED for -- a manager could only see a node's schedule as a side effect of `reports`, and
       could not see it at all on a node whose other builders were refusing. Half of H6; the other
       half is `sett-set`, which is a WRITE and therefore not a verb (see ctrl_settings_build). */
    /* AND SO DOES SETTINGS, which needed nothing but this line: its builder has read a key list
       since it was written, and until now no medium could produce one. `sett station` is the
       commissioning answer without the schedule behind it. */
    { "sett", _REQ(IOTDATA_NODE_TLV_SETTINGS), IOTDATA_NODE_CONTROL_ARG_KEYS, 0 },
    /* EVERY REPORT, IN TYPE ORDER -- the one row that names no single subject, because it asks for
       all of them. Its `subject' is therefore unused: ARG_REPORTS writes one entry per reportable
       type and never reaches the prefix. Spelled with the TLV said explicitly, as every row is. */
    { "reports", IOTDATA_NODE_TLV_REQUEST, 0, 0, IOTDATA_NODE_CONTROL_ARG_REPORTS, 0 },

    /* --- node control ------------------------------------------------------------------------ */
    { "boot", _CMD(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_REBOOT), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },

    /* --- diag -------------------------------------------------------------------------------- */
    { "diag-bbox-enable", _CMD(IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_ENABLE), IOTDATA_NODE_CONTROL_ARG_FIXED, 1 },
    { "diag-bbox-disable", _CMD(IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_ENABLE), IOTDATA_NODE_CONTROL_ARG_FIXED, 0 },
    { "diag-bbox-clear", _CMD(IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_CLEAR), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    { "diag-bbox-dump", _CMD(IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_BBOX_DUMP), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    /* RAW BYTES STRAIGHT AT THE RADIO, which is a measuring instrument and not a feature. It exists
       because the frame-length fault is in a TRANSPORT, and a transport cannot be tested through a
       protocol that rides on it: a content transfer needs offers, a manifest, a store and a working
       radio, so when it fails it has implicated all five. One known byte count, written to the
       radio and nothing else, implicates exactly one thing.
       THE SIZE IS THE WORD, following diag-bbox-enable/disable, which likewise differ only by the
       u8 they fix. A count is a u8 so 240 is expressible, and these two bracket the 119-byte tear:
       120 is the last size that fits inside the module's buffer, 240 the largest a frame may be. */
    { "diag-inject-120", _CMD(IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_INJECT), IOTDATA_NODE_CONTROL_ARG_FIXED, 120 },
    { "diag-inject-240", _CMD(IOTDATA_NODE_SUBJECT_RECORDER, IOTDATA_NODE_ACTION_DIAG_INJECT), IOTDATA_NODE_CONTROL_ARG_FIXED, 240 },
    /* `diag-cart-enable` AND `diag-cart-disable` WERE HERE and are gone (I.18/I.6, 2026-12-08).
       They were platform NAMES for an application verb, which is the defect rather than the
       numbering: the cart is one deployment's hardware, the gateway does not implement it, and this
       table is the protocol's vocabulary. It is the relay's own CONTROL key now -- sent over the air
       by key with `ctrl-send`, exactly as `measure` is, and named on the relay's own console by the
       `_APP` entry it registers with iotdata_node_control_init(). */
    /* --- node management --------------------------------------------------------------------- */
    { "node-stations-dump", _CMD(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_STATIONS_DUMP), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    /* `node-filters-update` and `node-filters-clear` WERE HERE and are retired (2026-12-06): the
       filter policy is SETTINGS key FILTER, so it is written with `sett-set filter=...` and not with
       a verb. The dump stays -- it asks a node to print its live table, including the automatic rows
       no setting carries, which is a question and not a change. */
    { "node-filters-dump", _CMD(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_FILTERS_DUMP), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    /* node-ROLLBACK and not a bare `rollback`, for the reason the console table states: one verb per
       prefix, and a bare name needs a console verb of its own to be typeable at all. `boot` gets
       away with it only because a console BUILTIN shadows it. This way `node rollback` works, the
       `node` usage lists it, and the wire name matches its subject. */
    { "node-rollback", _CMD(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_ROLLBACK), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    /* TWO WORDS FOR ONE ACTION, and the scope rides in `fixed` rather than being typed (2026-12-07,
       I.19). `ARG_STATION` already emits exactly what the action has always documented -- "args:
       identity token, then RESET_*", i.e. { u16 station, u8 action-fixed-by-the-command } -- so
       reset needed no new argument kind at all, which is the strongest evidence that the token being
       a station id is the shape the protocol was written expecting.
     *
     * THE STATION TYPED IS THE TARGET'S OWN, which reads as a redundancy and is the guard: a node
       refuses unless the token equals its own id, so a BROADCAST reset asks every node to check a
       number that can match at most one of them. Saying it twice -- once to address the frame, once
       inside it -- is how one frame is stopped from clearing a site.
     *
     * AND WHY TWO NAMES RATHER THAN `node-reset <station> <factory|defaults>`: an operator who
       mistypes the scope word in a verb that cannot be undone gets the WRONG RESET, and the
       vocabulary has no way to ask twice. Two words means the irreversible one has to be named in
       full, and `node-reset-defaults` cannot be reached by a typo in `node-reset-factory`. */
    { "node-reset-defaults", _CMD(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_RESET), IOTDATA_NODE_CONTROL_ARG_STATION, IOTDATA_NODE_RESET_DEFAULTS },
    { "node-reset-factory", _CMD(IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_RESET), IOTDATA_NODE_CONTROL_ARG_STATION, IOTDATA_NODE_RESET_FACTORY },
    /* --- content -----------------------------------------------------------------------------
       The store's words that have a wire equivalent. `insert` and `download` are NOT here and
       never will be in this shape: both are a byte stream, and the wire's answer to that is the
       CONTENT TLVs rather than a command with a very large argument. */
    { "content-list", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_LIST), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    { "content-delete", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_DELETE), IOTDATA_NODE_CONTROL_ARG_CONTENT, 0 },
    { "content-inspect", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_INSPECT), IOTDATA_NODE_CONTROL_ARG_CONTENT, 0 },
    { "content-validate", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_VALIDATE), IOTDATA_NODE_CONTROL_ARG_CONTENT, 0 },
    { "content-ota", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_OTA_STATUS), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    { "content-ota-apply", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_OTA_APPLY), IOTDATA_NODE_CONTROL_ARG_CONTENT, 0 },
    { "content-manifest", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_MANIFEST_SET), IOTDATA_NODE_CONTROL_ARG_MANIFEST, 0 },
    { "content-manifests", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_MANIFEST_LIST), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    { "content-advertise", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_ADVERTISE), IOTDATA_NODE_CONTROL_ARG_CONTENT_AUDIENCE, 0 },
    { "content-revoke", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_REVOKE), IOTDATA_NODE_CONTROL_ARG_CONTENT, 0 },
    { "content-forget", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_FORGET), IOTDATA_NODE_CONTROL_ARG_CONTENT, 0 },
    /* THE ONLY DOOR A SLEEPING NODE HAS ONTO "fetch this, now" -- a sensor's console is polled at
       boot and in-window only, and reaching it resets the node, which discards the heard offer the
       fetch would name. See IOTDATA_NODE_ACTION_CONTENT_FETCH. */
    { "content-fetch", _CMD(IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_FETCH), IOTDATA_NODE_CONTROL_ARG_CONTENT, 0 },
    /* --- mesh management --------------------------------------------------------------------- */
    { "mesh-peers-update", _CMD(IOTDATA_NODE_SUBJECT_MESH, IOTDATA_NODE_ACTION_MESH_PEERS_UPDATE), IOTDATA_NODE_CONTROL_ARG_STATION_ACTION, 0 },
    { "mesh-peers-clear", _CMD(IOTDATA_NODE_SUBJECT_MESH, IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
    { "mesh-peers-dump", _CMD(IOTDATA_NODE_SUBJECT_MESH, IOTDATA_NODE_ACTION_MESH_PEERS_DUMP), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },

/* `_REQ` AND `_CMD` GO AND `_APP` STAYS, which looks like an oversight and is the point: those two
   write entries for THIS table and nothing outside it may add one, while `_APP` writes an entry for
   an application's own table -- the one it hands to iotdata_node_control_init(). A device cannot
   spell its entry without it, so it survives the header deliberately. (Noted 2026-12-07 with I.20,
   because the next reader tidying up three macros into one #undef block would break the only
   documented way to name an application verb, and nothing in the tree would fail.) */
#undef _REQ
#undef _CMD
};

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Commands one device adds to the common set -- see iotdata_node_control_init. */
static const iotdata_node_control_command_t *_iotdata_node_control_app = NULL;
static uint8_t _iotdata_node_control_app_count = 0;

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* REGISTER A DEVICE'S OWN NAMED VERBS. Call once at startup, before anything resolves a word; the
   table must outlive the call, so it is a file-scope `static const` and never a local. Passing NULL
   deregisters, which is what the unit suite does between cases.

     *     static const iotdata_node_control_command_t app_commands[] = {
     *         { "calibrate", _APP(APP_CONTROL_CALIBRATE), IOTDATA_NODE_CONTROL_ARG_NONE, 0 },
     *     };
     *     iotdata_node_control_init(app_commands, 1);
     *
     * (THE ` * ` PREFIXES ON THOSE FOUR LINES ARE LOAD-BEARING, which is worth one sentence because
     * removing them looks like tidying. `control/ make check` finds this file's vocabulary with
     * `grep -oE "^[[:space:]]+\{ \"[a-z-]+\""`, so an example indented like a table entry IS a
     * table entry to it -- and the first draft of this comment duly failed the check with
     * `calibrate` reported as a verb the node has and the control tool does not offer. The checker
     * is right to be literal; the example just has to not impersonate the thing it describes.)

   WHAT IT BUYS AND WHAT IT DOES NOT. It makes the WORD resolvable in this binary -- nothing more.
   It does not advertise the command: the node's CONTROL inventory is `control_app_keys`, which the
   application states separately (a pointer inside a const `node_config`, so it comes through a
   pre-include macro and not through this call). It does not teach the gateway or the control tool
   the word either; see the three registrations in this file's banner, which is also why no caller
   exists. A device whose verb is not worth all three uses `ctrl-send <key>=<hex>` and needs none of
   this. Both halves are deliberate as of 2026-12-07 (I.20): keep the mechanism, document the cost.

   THE BUILT-INS WIN A COLLISION, by search order in iotdata_node_control_find() rather than by any
   check here -- so registering "boot" is not refused, it is simply never reached, and an operator
   keeps the meaning the platform gave the word. */
/* THE LINE IS HELD HERE, at the one seam every application's table passes through (I.6, built
   2026-12-08). Two claims, and each has been violated in this tree:

     A CONTROL KEY is the platform's by allocation or the application's by being 0x80 or above.
     Anything else is a number nobody owns: it reads as a platform feature to every operator and
     every tool, and the day the platform allocates it the two verbs answer for each other.

     A SUBSYSTEM ACTION (subject 0x40..0x7F -- NODE, MESH, RECORDER, STORE) must be 0x80 or above
     when an application registers it. This is the exact shape the cart had until this morning:
     `RECORDER/0x03`, an application's verb wearing a system action number, declared in the
     protocol header beside the recorder's own three. Nothing refused it, and the gateway -- which
     has no cart -- carried a wire encoding for it. A verb no second implementation could be
     expected to have is not a protocol verb.

   ASSERTED, NOT RETURNED. A table is a compile-time constant in every caller: a bad entry is a
   programming error present on the first boot and every boot after, not a condition to handle, and
   a node that quietly dropped the offending row would be a node whose console is missing a verb for
   reasons nobody can see. See [[iotdata-context-pointer-contract]]'s reasoning -- same class. */
static inline void iotdata_node_control_init(const iotdata_node_control_command_t *const app, const uint8_t count) {
    for (uint8_t i = 0; i < ((app != NULL) ? count : (uint8_t)0); i++) {
        if (app[i].tlv == IOTDATA_NODE_TLV_CONTROL)
            assert(app[i].subject >= IOTDATA_NODE_SUBJECT_PROPRIETARY || iotdata_node_control_key_is_platform(app[i].subject));
        else if (app[i].subject >= IOTDATA_NODE_SUBJECT_SUBSYSTEM && app[i].subject < IOTDATA_NODE_SUBJECT_PROPRIETARY)
            assert(app[i].action >= IOTDATA_NODE_ACTION_PROPRIETARY);
    }
    _iotdata_node_control_app = app;
    _iotdata_node_control_app_count = (app != NULL) ? count : 0;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline const iotdata_node_control_command_t *iotdata_node_control_find(const char *const name) {
    if (name == NULL)
        return NULL;
    for (uint8_t i = 0; i < ((uint8_t)(sizeof(iotdata_node_control_commands) / sizeof(iotdata_node_control_commands[0]))); i++) // builtins first
        if (strcmp(iotdata_node_control_commands[i].name, name) == 0)
            return &iotdata_node_control_commands[i];
    for (uint8_t i = 0; i < _iotdata_node_control_app_count; i++)
        if (strcmp(_iotdata_node_control_app[i].name, name) == 0)
            return &_iotdata_node_control_app[i];
    return NULL;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline const iotdata_node_control_command_t *iotdata_node_control_at(const uint8_t index) {
    if (index < ((uint8_t)(sizeof(iotdata_node_control_commands) / sizeof(iotdata_node_control_commands[0]))))
        return &iotdata_node_control_commands[index];
    const uint8_t i = (uint8_t)(index - ((uint8_t)(sizeof(iotdata_node_control_commands) / sizeof(iotdata_node_control_commands[0]))));
    return (i < _iotdata_node_control_app_count) ? &_iotdata_node_control_app[i] : NULL;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// PACKAGING
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Build the CONTROL payload for one command. Returns false when nothing was added. */
static inline bool iotdata_node_control_build(iotdata_kvr_t *const kv, const iotdata_node_control_command_t *const c, const iotdata_node_control_args_t *const a) {
    if (kv == NULL || c == NULL || a == NULL)
        return false;
    static uint8_t v[IOTDATA_TLV_VALUE_MAX]; // XXX
    uint8_t n = _iotdata_node_control_prefix(c, v);

    switch (c->arg) {
    case IOTDATA_NODE_CONTROL_ARG_NONE:
        break;
    case IOTDATA_NODE_CONTROL_ARG_FIXED:
        v[n++] = c->fixed;
        break;
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS: {
        const uint8_t want = (c->fixed == IOTDATA_NODE_CONTROL_SCOPE_FROM_REQUEST) ? a->scope_status : c->fixed;
        /* A ZERO STATUS SCOPE IS OMITTABLE, because an absent one already means "the default
           groups": sending an explicit zero says the same thing a second time and costs a byte.
           THIS USED TO BE SHARED WITH FILTERS, which could NOT omit its zero -- FILTERS_SCOPE_ALL is
           0x00 and means "every entry", so dropping the byte turned "clear all" into "no argument".
           That whole asymmetry went with the filter verbs: a filter row is cleared by writing it,
           and the scope vocabulary has no wire form left. */
        if (want != 0u)
            v[n++] = want;
        break;
    }
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_CONTENT:
        /*
         * THE SCOPE BYTE GOES WHENEVER AN ID FOLLOWS, even when it is zero, because an id's
         * MEANING is its position: the builder reads the selection as [scope][id:u24]* and a
         * dropped leading zero would slide every id one byte left and make the first two bytes of
         * the first one read as a scope and a part of an id. The STATUS case above can omit a zero
         * because nothing follows it.
         *
         * With no ids and the ITEMS scope, nothing goes at all -- the empty selection, which the
         * seam defines as "everything" and which is exactly what `cont` with no words means.
         */
        if (a->contents_count > 0u) {
            v[n++] = a->scope_content;
            for (uint8_t ci = 0; ci < a->contents_count; ci++) {
                v[n++] = (uint8_t)(a->contents[ci] >> 16);
                v[n++] = (uint8_t)(a->contents[ci] >> 8);
                v[n++] = (uint8_t)a->contents[ci];
            }
        } else if (a->scope_content != 0u)
            v[n++] = a->scope_content;
        break;
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_CONFIG_IDS:
        /* `[scope][id:u8]*'. ONE BYTE PER ROW SINCE 2026-12-06, because a row id is a kvr KEY now
           and not a twelve-bit unit of CONFIG's own -- so this is the same `[scope][key]*' shape
           STATUS uses below, which is what the normalisation was for.
           THE SCOPE BYTE GOES WHENEVER AN ID FOLLOWS, zero or not, for the reason CONTENT's and
           STATUS's do: an id's meaning is its position. */
        if (a->configs_count > 0u) {
            v[n++] = a->scope_config;
            for (uint8_t ci = 0; ci < a->configs_count && ci < (uint8_t)IOTDATA_NODE_CONTROL_CONFIGS_MAX; ci++)
                v[n++] = (uint8_t)a->configs[ci];
        } else if (a->scope_config != 0u)
            v[n++] = a->scope_config;
        break;
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS_KEYS:
        /* `[scope][key]*' -- the shape the ARG_KEYS note below predicted a subject with BOTH would
           need. STATUS is that subject: six groups over forty keys.
           THE SCOPE BYTE GOES WHENEVER A KEY FOLLOWS, even when it is zero, for exactly the reason
           CONTENT's does: a key's MEANING is its position, so a dropped leading zero would slide
           every key one byte left and the first would be read as the scope. With no keys the zero
           is omittable again, which is what `stat' with no words has always sent. */
        if (a->keys_count > 0u) {
            v[n++] = a->scope_status;
            for (uint8_t ki = 0; ki < a->keys_count && ki < (uint8_t)IOTDATA_NODE_CONTROL_KEYS_MAX; ki++)
                v[n++] = a->keys[ki];
        } else if (a->scope_status != 0u)
            v[n++] = a->scope_status;
        break;
    case IOTDATA_NODE_CONTROL_ARG_KEYS:
        /* ONE BYTE PER KEY, IN THE ORDER THEY WERE NAMED, and no leading anything: the subjects
           that take this selection are the ones with no scope vocabulary of their own, so the keys
           start where the selection starts. A subject with both would put its scope first --
           `[scope][key]*`, CONTENT's shape -- and would need its own arg kind to say so.
           NOTHING GOES WHEN NOTHING WAS NAMED, which is the unqualified request and is exactly
           what `vers` with no words has always sent. */
        for (uint8_t ki = 0; ki < a->keys_count && ki < (uint8_t)IOTDATA_NODE_CONTROL_KEYS_MAX; ki++)
            v[n++] = a->keys[ki];
        break;
    case IOTDATA_NODE_CONTROL_ARG_STATION:
    case IOTDATA_NODE_CONTROL_ARG_STATION_ACTION:
        v[n++] = (uint8_t)(a->station >> 8);
        v[n++] = (uint8_t)a->station;
        v[n++] = (c->arg == IOTDATA_NODE_CONTROL_ARG_STATION) ? c->fixed : a->action;
        break;
    case IOTDATA_NODE_CONTROL_ARG_CONTENT:
        /* Big-endian u24, like every other multi-byte field here. Sent even when zero: a content
           command with no id is not a command with a default, it is one that will be refused, and
           refusing it at the node keeps that decision in one place. */
        v[n++] = (uint8_t)(a->content >> 16);
        v[n++] = (uint8_t)(a->content >> 8);
        v[n++] = (uint8_t)a->content;
        break;
    case IOTDATA_NODE_CONTROL_ARG_CONTENT_AUDIENCE:
        v[n++] = (uint8_t)(a->content >> 16);
        v[n++] = (uint8_t)(a->content >> 8);
        v[n++] = (uint8_t)a->content;
        /* WHO THE OFFER IS FOR, which is not who the COMMAND is for: `target` drives the node that
           will advertise, and this is the audience it will advertise TO. Station 0 is not a
           station, so an unsaid audience means everybody -- and the substitution is made here
           rather than in each medium, so a console and a JSON request cannot disagree about what
           saying nothing means. */
        {
            const uint16_t audience = (a->station == 0u) ? (uint16_t)IOTDATA_STATION_BROADCAST : a->station;
            v[n++] = (uint8_t)(audience >> 8);
            v[n++] = (uint8_t)audience;
        }
        break;
    case IOTDATA_NODE_CONTROL_ARG_MANIFEST: {
        v[n++] = (uint8_t)(a->content >> 16);
        v[n++] = (uint8_t)(a->content >> 8);
        v[n++] = (uint8_t)a->content;
        v[n++] = a->content_encoding;
        v[n++] = (uint8_t)(a->content_expiry_m >> 8);
        v[n++] = (uint8_t)a->content_expiry_m;
        v[n++] = (uint8_t)(a->content_sig >> 16);
        v[n++] = (uint8_t)(a->content_sig >> 8);
        v[n++] = (uint8_t)a->content_sig;
        /* NUL-TERMINATED, as it is in the MANIFEST TLV itself (§3) and for the same reason: there
           is then no length field to disagree with the value's own, and a lone NUL is no name. */
        for (const char *p3 = a->content_name; *p3 != '\0' && (size_t)n + 1u < sizeof(v); p3++)
            v[n++] = (uint8_t)*p3;
        v[n++] = 0u;
        break;
    }
    case IOTDATA_NODE_CONTROL_ARG_REPORTS:
        /* every report that can be asked for, which is now every system type: a node with nothing
           to say for one answers it empty, and empty is an answer. ONE BARE SUBJECT EACH -- the
           subject is the key and an unqualified request has no value, so `kvr_add_flag' says it. */
        for (uint8_t type = 0; type < IOTDATA_NODE_TLV_SYSTEM_COUNT; type++)
            if (iotdata_node_tlv_is_reportable(type))
                iotdata_kvr_add_flag(kv, type);
        return !kv->overflow && kv->len > 0;
    default:
        return false;
    }
    return iotdata_kvr_add(kv, c->subject, v, n);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE REPORTS -- plural since the split, one per type
//
// The other direction: not a command being sent to a node, but a node saying what it may be ASKED
// (REQUEST's own report) and which commands it ACCEPTS (CONTROL's). That answer is how a manager
// discovers a device instead of being configured with a list of what it ought to support, so it has
// to be true rather than aspirational -- a node that advertises a key it does not service sends
// whoever asked on a wild goose chase.
//
// EVERY node answers the same eight, so they are unconditional: the six reports the node layer
// builds -- version, variant, request, control, status, config -- plus DIAGNOSTICS and REBOOT.
//
// Those last two are universal by DEFINITION rather than by coincidence. A reboot means restarting
// whatever this node is: an MCU restarts itself, an application restarts its own process, and
// neither reboots the machine it happens to be running on. And a diagnostics request is always
// answerable, because "no records" is an answer -- the same rule VARIANT already follows, where a
// node with no telemetry sends the TLV empty rather than staying silent.
//
// What is left over is genuinely per-device, and it is little: whether this node is part of a mesh
// and therefore keeps the tables, and whatever commands the device adds of its own.
// -----------------------------------------------------------------------------------------------------------------------------------------

typedef struct {
    const uint8_t *actions; /* (subject, action) PAIRS: whatever else this device implements */
    uint8_t actions_count;  /* the number of PAIRS, not of bytes */
} iotdata_node_control_report_t;

/*
 * THE INVENTORY IS NOW TWO INVENTORIES, one per type, which is the split finishing what the
 * selection started (2026-11-27).
 *
 * TABLE 2b said CONTROL's scope was "none defined (an inventory has no parts)" and that was wrong
 * in the same way VERSION's row was wrong: `REQUEST` is what you may ASK this node for and
 * `CONTROL` is what you may TELL it to do, they are gathered from different places, and a manager
 * that wants one does not want the other. 2026-11-26 made them separately SELECTABLE, which was
 * that finding expressed as two keys of one report; this is the same finding expressed as two
 * reports.
 *
 * AND THE SELECTION INSIDE EACH IS A LIST OF SUBJECTS (2026-11-27), which is the second half of
 * the same correction. While each report had one fixed key, its selection had that key to narrow
 * and nothing else -- the same answer said twice -- so an inventory could only be asked wholesale.
 * Keying by SUBJECT makes the narrowing the useful one, and `iotdata_node_select_has_key` is now
 * asked PER SUBJECT inside the loop rather than once outside it:
 *
 *     requ version status     which of VERSION and STATUS may I ask you for?
 *     ctrl mesh               what may I tell you to do about the mesh?
 *
 * An empty selection is still everything, and a selection naming a subject this node does not
 * admit still comes back EMPTY rather than whole -- the rule the seam keeps everywhere.
 *
 * Both are literally a list of the messages you could send: each entry is the VALUE a REQUEST or a
 * CONTROL would carry, in the encoding it would take on the wire. That is more informative than the
 * old list of key flags, which could say a node took diagnostics commands but never which -- and it
 * needs no second format to describe the first.
 */
/* WHAT MAY BE SENT AS A REQUEST, which is both halves now that the verbs travel here (2026-12-06):
 *
 *   an ASKABLE SUBJECT   one empty-valued entry -- "you may ask me this"
 *   a SUBSYSTEM VERB     one entry per verb, key = subject, value = the action
 *
 * The two are told apart by the key's own range, exactly as they are on the way in, so an inventory
 * entry and the command it describes have the same shape -- which is the property that made the
 * inventory worth having and is now true of commands as well as questions.
 *
 * `r` MAY BE NULL, for a caller that wants only the askable set. */
static inline int iotdata_node_request_encode(iotdata_kvr_t *const kv, const iotdata_node_control_report_t *const r, const uint8_t *const sel, const size_t sellen) {
    if (kv == NULL)
        return -1;
    /* ONE EMPTY-VALUED ENTRY PER ASKABLE SUBJECT, and the selection is tested PER SUBJECT rather
       than once for the whole report -- which is what the subject-as-key change bought here. */
    for (uint8_t type = 0; type < IOTDATA_NODE_TLV_SYSTEM_COUNT; type++)
        if (iotdata_node_tlv_is_reportable(type) && iotdata_node_select_has_key(sel, sellen, type))
            iotdata_kvr_add_flag(kv, type);
    /* THE PLATFORM'S OWN VERBS, which every node has whatever else it implements. */
    if (iotdata_node_select_has_key(sel, sellen, IOTDATA_NODE_SUBJECT_NODE)) {
        static const uint8_t node_actions[] = { IOTDATA_NODE_ACTION_NODE_REBOOT, IOTDATA_NODE_ACTION_NODE_RESET };
        for (size_t i = 0; i < sizeof(node_actions) / sizeof(node_actions[0]); i++)
            iotdata_kvr_add(kv, IOTDATA_NODE_SUBJECT_NODE, &node_actions[i], 1);
    }
    /* whatever the device adds of its own, which it still declares as (subject, action) PAIRS: the
       pair is how a device NAMES a verb, and the split of it across key and value is the wire's. */
    for (uint8_t i = 0; r != NULL && i < r->actions_count; i++) {
        const uint8_t *const pair = r->actions + (size_t)i * 2u;
        if (iotdata_node_select_has_key(sel, sellen, pair[0]))
            iotdata_kvr_add(kv, pair[0], pair + 1, 1);
    }
    return kv->overflow ? -1 : (int)kv->len;
}

/* WHAT MAY BE SENT AS A CONTROL: the APPLICATION's own keys, one empty-valued entry each.
 *
 * THIS USED TO BE THE VERB INVENTORY and the verbs are REQUEST's now (2026-12-06), so what is left
 * is the thing CONTROL became: a list of keys the application allocated, in a space the platform
 * does not touch. An empty value is "you may send me this", exactly as an askable subject is, and
 * the platform cannot say more than that -- it does not know what any of them take.
 *
 * A NODE WITH NO APPLICATION COMMANDS ANSWERS EMPTILY, which is an answer and the common case: of
 * the five apps in this tree only the relay has one. */
static inline int iotdata_node_control_encode(iotdata_kvr_t *const kv, const uint8_t *const keys, const uint8_t keys_count, const uint8_t *const sel, const size_t sellen) {
    if (kv == NULL)
        return -1;
    for (uint8_t i = 0; keys != NULL && i < keys_count; i++)
        if (iotdata_node_select_has_key(sel, sellen, keys[i]))
            iotdata_kvr_add_flag(kv, keys[i]);
    return kv->overflow ? -1 : (int)kv->len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE WORDS AN ARGUMENT CAN BE
//
// Shared by every medium and by none of them in particular: a scope is spelled "mesh" whether it
// arrived as a JSON member or as a console token. They sit above the adapters, and outside the
// JSON guard, because a node built without JSON still has a console.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* A STATUS scope: "node", "mesh", "node,mesh". The words belong to the TLV they scope, so they are
   defined once in iotdata_node_status.h -- which this header therefore expects to have been
   included first -- and a request typed at a console spells them exactly as the JSON does. */
#define iotdata_node_control_scope_status(s) iotdata_node_status_scope_from_name(s)

static inline uint8_t iotdata_node_control_scope_filter(const char *const s) {
    if (s != NULL) {
        if (strcmp(s, "manual") == 0)
            return IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_MANUAL;
        if (strcmp(s, "auto") == 0)
            return IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_AUTO;
    }
    return IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_ALL;
}

static inline uint8_t iotdata_node_control_action(const char *const s) {
    if (s != NULL) {
        if (strcmp(s, "block") == 0)
            return IOTDATA_NODE_CONTROL_NODE_FILTERS_BLOCK;
        if (strcmp(s, "allow") == 0)
            return IOTDATA_NODE_CONTROL_NODE_FILTERS_ALLOW;
    }
    return IOTDATA_NODE_CONTROL_NODE_FILTERS_NONE; /* "none", "remove", absent: no entry */
}

/* strtoul: every medium here parses a station id or a content id, JSON or not. It sits above the
   first of them rather than beside one, because both halves need it now. */
#include <stdlib.h>

/*
 * A STATION HAS TO BE THE WHOLE WORD, which this used to not check: it asked whether the first
 * character was a digit, and strtol stops at the first thing it does not like. So `57d` -- which is
 * exactly how every log line (`%03PRIX16`) and every MQTT topic in this system spells station
 * 0x57D -- parsed as decimal 57, and the command went to a different node without a word of
 * complaint. Typing back what you just read is the natural thing to do, and it silently addressed
 * somebody else.
 *
 * DECIMAL STAYS THE DEFAULT, because changing that would silently redirect every existing script;
 * what is refused now is a word that is neither wholly decimal nor 0x-prefixed hex. The mistake
 * names itself instead of being delivered. A content id is the other way round -- hex by default,
 * see _iotdata_node_control_is_content -- because ids are only ever legible that way.
 */
static inline bool _iotdata_node_control_is_station(const char *const s) {
    if (s == NULL || s[0] == '\0')
        return false;
    char *end = NULL;
    const unsigned long v = strtoul(s, &end, (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10);
    return end != NULL && *end == '\0' && v <= (unsigned long)IOTDATA_STATION_MAX;
}

/* ONE PARSE FOR THE PREDICATE AND THE VALUE, as a content id already has. The call sites used
   strtol with base 0, which also reads a leading zero as OCTAL -- `057` was station 47. */
static inline uint16_t iotdata_node_control_station(const char *const s) {
    if (s == NULL)
        return 0u;
    return (uint16_t)(strtoul(s, NULL, (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10) & 0x0FFFu);
}
static inline bool _iotdata_node_control_is_action(const char *const s) {
    return s != NULL && (strcmp(s, "none") == 0 || strcmp(s, "remove") == 0 || strcmp(s, "block") == 0 || strcmp(s, "allow") == 0);
}
static inline bool _iotdata_node_control_is_scope_filter(const char *const s) {
    return s != NULL && (strcmp(s, "all") == 0 || strcmp(s, "manual") == 0 || strcmp(s, "auto") == 0);
}
static inline bool _iotdata_node_control_is_scope_status(const char *const s) {
    return iotdata_node_status_scope_is_name(s);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// MEDIA: A CONSOLE
//
// argv joined with '-', longest match first: `mesh peers dump` and `mesh-peers-dump` are the same
// command, so an operator can type it either way and neither spelling is a second vocabulary. The
// longest match matters because the trailing words may be ARGUMENTS -- `mesh peers update 0x537
// remove` has to resolve to mesh-peers-update with two arguments, not fail looking for a command
// called mesh-peers-update-0x537-remove.
//
// Whatever is left after the name is read positionally: a station, then an action or scope. That
// is looser than JSON's named members, which is the nature of a console; what matters is that both
// end at the same iotdata_node_control_args_t and the same iotdata_node_control_build.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* A content id is typed in hex far more often than in decimal -- §4's allocation is
   (station << 12) | counter, which is only legible as hex -- so a bare `1a2b3c` is read as hex and
   an explicit `0x`/`0` prefix still means what C says it means. */
/* A CONFIG ROW ID, hex or decimal, bounded by the id space -- the same shape as a station and a
   content id above, and for the same reason: these come off a command line and must be refused
   rather than clamped. NOT a row NAME: those live in the application's table, which this file
   cannot see (see the ARG_SCOPE_CONFIG_IDS parser). */
static inline bool _iotdata_node_control_is_config(const char *const s) {
    if (s == NULL || s[0] == '\0')
        return false;
    char *end = NULL;
    const unsigned long v = strtoul(s, &end, (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10);
    return end != NULL && *end == '\0' && v <= (unsigned long)IOTDATA_NODE_CONFIG_ID_MAX;
}

static inline bool _iotdata_node_control_is_content(const char *const s) {
    if (s == NULL || s[0] == '\0')
        return false;
    char *end = NULL;
    const unsigned long v = strtoul(s, &end, (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 0 : 16);
    return end != NULL && *end == '\0' && v <= 0xFFFFFFuL;
}
static inline uint32_t iotdata_node_control_content(const char *const s) {
    if (s == NULL)
        return 0u;
    return (uint32_t)(strtoul(s, NULL, (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 0 : 16) & 0xFFFFFFuL);
}

#define IOTDATA_NODE_CONTROL_ARGV_NAME_MAX 48

/* Read the words after the name, positionally, as the arguments THIS command takes. Returns false
   if they cannot all be consumed -- too many, too few, or a word that is not one of ours -- which
   is what makes the longest-match loop safe: a name that matches but cannot own its remainder is
   not the command that was typed. */
static inline bool _iotdata_node_control_argv_args(const iotdata_node_control_command_t *const c, char **const argv, const int first, const int argc, iotdata_node_control_args_t *const args) {
    const int n = argc - first;
    switch (c->arg) {
    case IOTDATA_NODE_CONTROL_ARG_NONE:
    case IOTDATA_NODE_CONTROL_ARG_FIXED:
    case IOTDATA_NODE_CONTROL_ARG_REPORTS:
        return n == 0;
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS:
        if (n == 0)
            return true;
        /* NAMED ON THE WAY OUT, so a console can say WHICH word rather than "bad arguments". The
           refusal itself is the `false`; this is what makes it answerable. */
        if (n != 1 || !_iotdata_node_control_is_scope_status(argv[first])) {
            if (n >= 1 && argv[first] != NULL)
                (void)snprintf(args->scope_unknown, sizeof(args->scope_unknown), "%.*s", (int)(sizeof(args->scope_unknown) - 1u), argv[first]);
            return false;
        }
        args->scope_status = iotdata_node_control_scope_status(argv[first]);
        return true;
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_CONTENT:
        /* POSITIONAL: [<scope>] [<id> ...], and an id cannot be typed without the scope -- not a
           parser convenience but the wire's shape, since the scope byte is what puts the first id
           at the offset the builder reads it from.
           ONE WORD PER ID, which is how a console says a list: `cont items 1a2b3c 4d5e6f`. Too
           many is a PARSE FAILURE rather than a truncation, so the answer a selection gets is
           always the one that was asked for. */
        if (n == 0)
            return true;
        if (!iotdata_node_content_scope_is_valid(argv[first]))
            return false;
        args->scope_content = iotdata_node_content_scope_from_name(argv[first]);
        if (n - 1 > (int)IOTDATA_NODE_CONTROL_CONTENTS_MAX)
            return false;
        for (int ai = first + 1; ai < argc; ai++) {
            if (!_iotdata_node_control_is_content(argv[ai]))
                return false;
            /* A ZERO IS NOT AN ID AND SO IS NOT A SELECTION -- 0 is "unsaid" in every medium that
               reaches this struct, and §4 leaves it unassignable, so typing it asks the unqualified
               question rather than a question about nothing. */
            const uint32_t cid = iotdata_node_control_content(argv[ai]);
            if (cid != 0u)
                args->contents[args->contents_count++] = cid;
        }
        args->content = args->contents[0];
        return true;
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_CONFIG_IDS:
        /* THE SCOPE FIRST AND THEN ROW IDS: `conf all 0x104 0x105'.
         *
         * NUMBERS AND NOT NAMES, WHICH IS NOT AN OVERSIGHT. Every other selection in this file
           resolves WORDS, because its vocabulary lives in the protocol header and this file can see
           it. CONFIG's row names cannot: they are the application's X-macro table, compiled into
           the app and invisible from here -- which is the same fact that keeps CONFIG's system key
           half reserved and empty. A console standing on the device resolves names through
           iotdata_node_console_config; a request assembled HERE can only carry the id. */
        if (n == 0)
            return true;
        if (!iotdata_node_config_scope_is_name(argv[first]))
            return false;
        args->scope_config = iotdata_node_config_scope_from_name(argv[first]);
        if (n - 1 > (int)IOTDATA_NODE_CONTROL_CONFIGS_MAX) {
            args->configs_overflow = true;
            return false;
        }
        for (int ai = first + 1; ai < argc; ai++) {
            if (!_iotdata_node_control_is_config(argv[ai]))
                return false; /* not a row id: refused, not read as the unqualified question */
            args->configs[args->configs_count++] = (uint16_t)strtoul(argv[ai], NULL, (argv[ai][0] == '0' && (argv[ai][1] == 'x' || argv[ai][1] == 'X')) ? 16 : 10);
        }
        return true;
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS_KEYS:
        /* THE SCOPE FIRST AND THEN KEYS: `stat node supply-mv'. The scope is required before any
           key, because the wire puts it first and a key list with no scope in front of it would be
           read as a scope plus a short list. Naming no words at all is still the whole report. */
        if (n == 0)
            return true;
        if (!_iotdata_node_control_is_scope_status(argv[first]))
            return false;
        args->scope_status = iotdata_node_control_scope_status(argv[first]);
        if (n - 1 > (int)IOTDATA_NODE_CONTROL_KEYS_MAX) {
            args->keys_overflow = true;
            return false;
        }
        for (int ai = first + 1; ai < argc; ai++) {
            const int key = iotdata_node_tlv_key_from_name(c->subject, argv[ai]);
            if (key < 0) {
                (void)snprintf(args->keys_unknown, sizeof(args->keys_unknown), "%.*s", (int)(sizeof(args->keys_unknown) - 1u), argv[ai]);
                return false;
            }
            args->keys[args->keys_count++] = (uint8_t)key;
        }
        return true;
    case IOTDATA_NODE_CONTROL_ARG_KEYS:
        /* ONE WORD PER KEY, in the SUBJECT's own vocabulary: `vers serial image`. A word that is
           not one of that subject's keys is a PARSE FAILURE and not a key number, which is what
           keeps the longest-match loop honest -- and what stops `vers 3` meaning the serial by
           accident. The names are the ones the key table carries, so they are the same words the
           answer comes back under. */
        if (n > (int)IOTDATA_NODE_CONTROL_KEYS_MAX) {
            args->keys_overflow = true;
            return false;
        }
        for (int ai = first; ai < argc; ai++) {
            const int key = iotdata_node_tlv_key_from_name(c->subject, argv[ai]);
            if (key < 0) {
                /* CLIPPED ON PURPOSE AND SAID SO: `%.*s` rather than `%s`, because a word longer
                   than any real key name is already an answer -- and because a bare `%s` into a
                   fixed buffer is a truncation the compiler is right to refuse (the gateway builds
                   with -Werror=format-truncation). */
                (void)snprintf(args->keys_unknown, sizeof(args->keys_unknown), "%.*s", (int)(sizeof(args->keys_unknown) - 1u), argv[ai]);
                return false;
            }
            args->keys[args->keys_count++] = (uint8_t)key;
        }
        return true;
    case IOTDATA_NODE_CONTROL_ARG_CONTENT:
        if (n != 1 || !_iotdata_node_control_is_content(argv[first]))
            return false;
        args->content = iotdata_node_control_content(argv[first]);
        return true;
    case IOTDATA_NODE_CONTROL_ARG_CONTENT_AUDIENCE:
        if (n < 1 || n > 2 || !_iotdata_node_control_is_content(argv[first]))
            return false;
        args->content = iotdata_node_control_content(argv[first]);
        if (n == 2) {
            if (!_iotdata_node_control_is_station(argv[first + 1]))
                return false;
            args->station = iotdata_node_control_station(argv[first + 1]);
        }
        return true; /* no audience typed leaves station 0, which the pack reads as everybody */
    case IOTDATA_NODE_CONTROL_ARG_MANIFEST:
        /* POSITIONAL: <id> <sig-id|self> [name] [expiry] [encoding].
         *
         * THE SIGNATURE IS REQUIRED HERE AND NOWHERE BELOW, which is the whole shape of §3's
         * "mandatory to provide, optional to use". The codec takes any value and the offers table
         * keeps any value -- forgiving, because a manifest arriving off the air may legitimately
         * carry 0 (it IS a signature stream), and refusing one would make this implementation the
         * arbiter of somebody else's. What is NOT forgiving is the place a PERSON states an offer:
         * there, forgetting the stream has to be impossible, so the field has no default and the
         * command does not parse without it.
         *
         * `self` IS HOW YOU SAY ZERO ON PURPOSE -- a signature stream's own manifest names no
         * stream, since hashing the hashes would recurse without end. So the field cannot be
         * omitted, and one of the things it may say is "none, because I am one": a deliberate
         * statement rather than an omission, which is exactly the distinction the requirement
         * exists to force. */
        if (n < 2 || n > 5 || !_iotdata_node_control_is_content(argv[first]))
            return false;
        args->content = iotdata_node_control_content(argv[first]);
        if (strcmp(argv[first + 1], "self") == 0 || strcmp(argv[first + 1], "none") == 0)
            args->content_sig = (uint32_t)IOTDATA_CONTENT_SIG_NONE;
        else if (!_iotdata_node_control_is_content(argv[first + 1]))
            return false;
        else
            args->content_sig = iotdata_node_control_content(argv[first + 1]);
        if (n >= 3)
            (void)snprintf(args->content_name, sizeof(args->content_name), "%s", argv[first + 2]);
        if (n >= 4) {
            if (strcmp(argv[first + 3], "indefinite") == 0)
                args->content_expiry_m = (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE;
            else {
                char *end = NULL;
                const unsigned long m = strtoul(argv[first + 3], &end, 10);
                if (end == argv[first + 3] || end == NULL || *end != '\0' || m > 0xFFFFuL)
                    return false;
                args->content_expiry_m = (uint16_t)m;
            }
        }
        if (n >= 5) {
            char *end = NULL;
            const unsigned long e = strtoul(argv[first + 4], &end, 16); /* two nibbles, so hex */
            if (end == argv[first + 4] || end == NULL || *end != '\0' || e > 0xFFuL)
                return false;
            args->content_encoding = (uint8_t)e;
        }
        return true;
    case IOTDATA_NODE_CONTROL_ARG_STATION:
    case IOTDATA_NODE_CONTROL_ARG_STATION_ACTION: {
        /* the action is optional and defaults to none, as it does in JSON, so that a station typed
           on its own means the same thing through either medium */
        const int most = (c->arg == IOTDATA_NODE_CONTROL_ARG_STATION_ACTION) ? 2 : 1;
        if (n < 1 || n > most || !_iotdata_node_control_is_station(argv[first]))
            return false;
        args->station = iotdata_node_control_station(argv[first]);
        if (n == 2) {
            if (!_iotdata_node_control_is_action(argv[first + 1]))
                return false;
            args->action = iotdata_node_control_action(argv[first + 1]);
        }
        return true;
    }
    default:
        return false;
    }
}

/* How a console SHOWS a command: the name with spaces for hyphens, and what may follow it. A
   console that writes its own version of this prints one that is subtly wrong the first time a row
   above changes, so both come from the table the parser reads. */
static inline const char *iotdata_node_control_argv_name(const iotdata_node_control_command_t *const c, char *const out, const size_t size) {
    size_t n = 0;
    if (out == NULL || size == 0)
        return "";
    if (c != NULL)
        for (const char *p = c->name; *p != '\0' && n + 1u < size; p++)
            out[n++] = (*p == '-') ? ' ' : *p;
    out[n] = '\0';
    return out;
}

static inline const char *iotdata_node_control_argv_help(const iotdata_node_control_command_t *const c) {
    switch ((c != NULL) ? c->arg : IOTDATA_NODE_CONTROL_ARG_NONE) {
    case IOTDATA_NODE_CONTROL_ARG_STATION:
        return " <station>";
    case IOTDATA_NODE_CONTROL_ARG_STATION_ACTION:
        return " <station> [none|remove|block|allow]";
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS:
        return " [node|mesh]";
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS_KEYS:
        return " [node|mesh] [key ...]";
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_CONFIG_IDS:
        return " [all|written] [id ...]";
    case IOTDATA_NODE_CONTROL_ARG_SCOPE_CONTENT:
        return " [items|manifests] [id ...]";
    case IOTDATA_NODE_CONTROL_ARG_CONTENT:
        return " <id>";
    case IOTDATA_NODE_CONTROL_ARG_CONTENT_AUDIENCE:
        return " <id> [station]";
    case IOTDATA_NODE_CONTROL_ARG_MANIFEST:
        return " <id> <sig-id|self> [name] [minutes|indefinite] [encoding-hex]";
    case IOTDATA_NODE_CONTROL_ARG_KEYS:
        /* THE SHAPE HERE AND THE WORDS SEPARATELY, because the words are the SUBJECT's and this
           returns a literal: iotdata_node_control_keys_help() renders them from the key table, so
           a console can print them without this header holding a second copy of the vocabulary. */
        return " [key ...]";
    default:
        return "";
    }
}

/* THE KEY NAMES A COMMAND WILL ACCEPT, pipe-separated, straight out of the key table -- so the
   words a usage line offers and the words the parser resolves cannot drift. Empty for a command
   that takes no key list, which is what lets a caller print it unconditionally. */
/* one word onto the pipe-separated list; false when it did not fit, and nothing half-written */
static inline bool _iotdata_node_control_help_word(char *const out, const size_t size, size_t *const at, const char *const word) {
    if (word == NULL)
        return true;
    const int n = snprintf(out + *at, size - *at, "%s%s", (*at > 0u) ? " | " : "", word);
    if (n < 0 || (size_t)n >= size - *at) {
        out[*at] = '\0'; /* what does not fit is dropped WHOLE: half a key name is not a word */
        return false;
    }
    *at += (size_t)n;
    return true;
}

static inline const char *iotdata_node_control_keys_help(const iotdata_node_control_command_t *const c, char *const out, const size_t size) {
    size_t at = 0;
    if (out == NULL || size == 0u)
        return "";
    out[0] = '\0';
    if (c == NULL || (c->arg != IOTDATA_NODE_CONTROL_ARG_KEYS && c->arg != IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS_KEYS))
        return out;
    /* A SUBJECT-KEYED COMMAND OFFERS SUBJECT NAMES, and WHICH subjects depends on the direction:
       `requ' offers what can be ASKED (the reportable types) and `ctrl' what can be TOLD (the
       subjects that bear verbs, NODE and MESH among them, which are not types and so come after
       the type loop). The proprietary half is not offered because it cannot be enumerated -- a
       vendor subject is still accepted by name if its type names itself. */
    if (iotdata_node_tlv_keys_by_subject(c->subject)) {
        const bool asking = (c->subject == (uint8_t)IOTDATA_NODE_TLV_REQUEST);
        for (uint8_t sub = 0; sub < IOTDATA_NODE_TLV_SYSTEM_COUNT; sub++)
            if ((asking ? iotdata_node_tlv_is_reportable(sub) : iotdata_node_subject_has_action(sub)) && !_iotdata_node_control_help_word(out, size, &at, iotdata_node_subject_name(sub)))
                return out;
        if (!asking) {
            static const uint8_t nontypes[] = { IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_SUBJECT_MESH };
            for (size_t i = 0; i < sizeof(nontypes) / sizeof(nontypes[0]); i++)
                if (!_iotdata_node_control_help_word(out, size, &at, iotdata_node_subject_name(nontypes[i])))
                    return out;
        }
        return out;
    }
    size_t count = 0;
    const iotdata_node_keydef_t *const tbl = iotdata_node_tlv_keys(c->subject, &count);
    for (size_t i = 0; tbl != NULL && i < count; i++)
        if (!_iotdata_node_control_help_word(out, size, &at, tbl[i].name))
            break;
    return out;
}

static inline const iotdata_node_control_command_t *iotdata_node_control_from_argv(const int argc, char **const argv, iotdata_node_control_args_t *const args, int *const consumed) {
    if (argv == NULL || args == NULL || argc <= 0)
        return NULL;
    *args = (iotdata_node_control_args_t){ 0 };
    args->target = args->targets[0] = IOTDATA_STATION_BROADCAST;
    args->targets_count = 1;
    args->scope_filter = IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_ALL;
    /* An unsaid expiry OFFERS indefinitely rather than revoking, which zero would do. */
    args->content_expiry_m = (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE;

    for (int words = argc; words >= 1; words--) {
        char name[IOTDATA_NODE_CONTROL_ARGV_NAME_MAX];
        size_t n = 0;
        bool fits = true;
        for (int i = 0; i < words && fits; i++) {
            const char *p2 = argv[i];
            if (i > 0 && n + 1u < sizeof(name))
                name[n++] = '-';
            for (; *p2 != '\0'; p2++) {
                if (n + 1u >= sizeof(name)) {
                    fits = false;
                    break;
                }
                name[n++] = *p2;
            }
        }
        if (fits) {
            name[n] = '\0';
            const iotdata_node_control_command_t *const c = iotdata_node_control_find(name);
            if (c != NULL)
                if (_iotdata_node_control_argv_args(c, argv, words, argc, args)) { /* the name matched but the rest cannot belong to it: keep shortening */
                    if (consumed != NULL)
                        *consumed = words;
                    return c;
                }
        }
    }
    return NULL;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// MEDIA: JSON
// -----------------------------------------------------------------------------------------------------------------------------------------

#if !defined(IOTDATA_NO_JSON)

#include <cjson/cJSON.h>

/* A station id, as a decimal or 0x string or a number, masked to the 12 bits the header carries. */
static inline uint16_t _iotdata_node_control_json_station(const cJSON *const j, const uint16_t absent) {
    if (j != NULL) {
        if (cJSON_IsString(j) && j->valuestring != NULL) {
            if (strcmp(j->valuestring, "all") == 0 || strcmp(j->valuestring, "broadcast") == 0)
                return IOTDATA_STATION_BROADCAST;
            return (uint16_t)(strtol(j->valuestring, NULL, 0) & 0x0FFF);
        }
        if (cJSON_IsNumber(j))
            return (uint16_t)(j->valueint & 0x0FFF);
    }
    return absent;
}

static inline const char *_iotdata_node_control_json_str(const cJSON *const root, const char *const name) {
    const cJSON *const j = cJSON_GetObjectItem(root, name);
    return (cJSON_IsString(j) && j->valuestring != NULL) ? j->valuestring : NULL;
}

/* A request object -> the command and its arguments. Returns NULL when the object names no command
   this node knows, which the caller reports rather than guessing at. */
/* One station, or a list of them. Duplicates are dropped and a broadcast anywhere in the list
   collapses it to a single broadcast -- both because sending the same node the same command twice
   is airtime for nothing, and because the alternative is a caller having to reason about whether
   its list overlaps. Returns how many are in `out`, always at least one. */
static inline uint8_t _iotdata_node_control_json_targets(const cJSON *const j, uint16_t *const out, const uint8_t max, bool *const overflow) {
    uint8_t n = 0;
    *overflow = false;
    if (cJSON_IsArray(j)) {
        const cJSON *e = NULL;
        cJSON_ArrayForEach(e, j) {
            const uint16_t st = _iotdata_node_control_json_station(e, IOTDATA_STATION_BROADCAST);
            if (st == IOTDATA_STATION_BROADCAST) {
                out[0] = IOTDATA_STATION_BROADCAST;
                return 1;
            }
            bool seen = false;
            for (uint8_t i = 0; i < n; i++)
                seen = seen || (out[i] == st);
            if (!seen) {
                if (n < max)
                    out[n++] = st;
                else
                    *overflow = true; /* silently dropping a station the caller named is not an option */
            }
        }
    }
    if (n == 0) { /* not a list, or an empty one: the single-target reading, broadcast when absent */
        out[0] = _iotdata_node_control_json_station(j, IOTDATA_STATION_BROADCAST);
        n = 1;
    }
    return n;
}

/* ONE content id, however JSON spelled it. A STRING is read the way the console reads a word --
   bare hex -- so that `{"cmd":"content-delete","content":"1a2b3c"}` and `content delete 1a2b3c`
   name one file. A number is accepted too and is then plainly decimal, which is what JSON means by
   a number. Anything else, or nothing, is 0: unsaid. */
static inline uint32_t _iotdata_node_control_json_content(const cJSON *const j) {
    if (cJSON_IsString(j) && j->valuestring != NULL)
        return iotdata_node_control_content(j->valuestring);
    if (cJSON_IsNumber(j) && j->valuedouble >= 0.0 && j->valuedouble <= 16777215.0)
        return (uint32_t)j->valuedouble;
    return 0u;
}

/* The CONTENT selection's ids: an ARRAY, or a single value for the one-object question, which are
   the same two spellings `target` takes above and for the same reason -- asking about one object is
   the common case and must not have to be written as a list of one.
   A ZERO IS DROPPED rather than stored, because 0 is "unsaid" everywhere this struct is filled from
   and §4 leaves it unassignable, so `"content":0` asks the unqualified question. NO DE-DUPLICATION,
   unlike the targets above: a repeated target would send the same frame twice, while a repeated id
   costs three bytes and changes no answer -- the codec that reads them says so. */
/* CONFIG'S ROWS, BY ID, from JSON: an array of ids, or one id. Numbers OR hex strings, because a
   manager writing by hand types 0x104 and a program emits 260 -- the same latitude every other id
   field here allows. 0 is not a row id and so reads as "unsaid", exactly as a content id does. */
static inline uint8_t _iotdata_node_control_json_configs(const cJSON *const j, uint16_t *const out, const uint8_t max, bool *const overflow) {
    uint8_t n = 0;
    *overflow = false;
    if (j == NULL)
        return 0;
    if (cJSON_IsArray(j)) {
        const cJSON *e = NULL;
        cJSON_ArrayForEach(e, j) {
            const uint32_t id = _iotdata_node_control_json_content(e);
            if (id > 0 && id <= (uint32_t)IOTDATA_NODE_CONFIG_ID_MAX) {
                if (n < max)
                    out[n++] = (uint16_t)id;
                else
                    *overflow = true;
            }
        }
        return n;
    }
    const uint32_t id = _iotdata_node_control_json_content(j);
    if (id != 0u && id <= (uint32_t)IOTDATA_NODE_CONFIG_ID_MAX)
        out[n++] = (uint16_t)id;
    return n;
}

static inline uint8_t _iotdata_node_control_json_contents(const cJSON *const j, uint32_t *const out, const uint8_t max, bool *const overflow) {
    uint8_t n = 0;
    *overflow = false;
    if (cJSON_IsArray(j)) {
        const cJSON *e = NULL;
        cJSON_ArrayForEach(e, j) {
            const uint32_t id = _iotdata_node_control_json_content(e);
            if (id > 0) {
                if (n < max)
                    out[n++] = id;
                else
                    *overflow = true; /* silently dropping an object the caller named is not an option */
            }
        }
        return n;
    }
    const uint32_t id = _iotdata_node_control_json_content(j);
    if (id != 0u)
        out[n++] = id;
    return n;
}

/* THE KEY SELECTION, HOWEVER JSON SPELLED IT -- an ARRAY of names, or ONE STRING holding several
 * separated by commas or spaces. Both, because both are natural and neither is wrong: a program
 * composing a request writes a list, and a person pasting one writes what they would have typed at
 * a console. `{"keys":"serial"}` and `{"keys":["serial"]}` are the same question.
 *
 * RESOLVED AGAINST THE COMMAND'S SUBJECT, which is why this takes the command: a key name means
 * nothing on its own. "image" is a VERSION key and also a STATUS key with a different number, and
 * "mesh" is neither. Without the subject this would have to guess, which is exactly the shape of
 * the `scope` member above -- read into all three scope vocabularies at once because the command
 * was not known yet -- and that is survivable for three one-byte scopes and not for nine key
 * tables.
 *
 * A WORD THAT IS NOT A KEY STOPS THE READ and is reported, rather than being skipped: a selection
 * with a word dropped out of it is a narrower question that will be answered as though it were the
 * one asked. */
static inline uint8_t _iotdata_node_control_json_keys(const cJSON *const j, const iotdata_node_control_command_t *const c, uint8_t *const out, const uint8_t max, bool *const overflow, char *const unknown, const size_t unknownsize) {
    uint8_t n = 0;
    *overflow = false;
    /* ONLY FOR THE COMMANDS THAT TAKE KEYS, which is the same forgiveness a stray `scope` member
       already gets: it is read into three fields above and ignored by whichever arg kind the
       command turns out to have. Without this check `{"cmd":"vari","keys":"names"}` would resolve
       (VARIANT has a key called `names`) and then be dropped by ARG_NONE without a word, which is
       the one outcome worth avoiding -- and `{"cmd":"boot","keys":...}` would be REFUSED for a
       word that was never going to mean anything. */
    if (j == NULL || c == NULL || (c->arg != IOTDATA_NODE_CONTROL_ARG_KEYS && c->arg != IOTDATA_NODE_CONTROL_ARG_SCOPE_STATUS_KEYS))
        return 0;
    const uint8_t subject = c->subject;
    if (cJSON_IsArray(j)) {
        const cJSON *e = NULL;
        cJSON_ArrayForEach(e, j) {
            if (cJSON_IsString(e) && e->valuestring) {
                const int key = iotdata_node_tlv_key_from_name(subject, e->valuestring);
                if (key < 0) {
                    (void)snprintf(unknown, unknownsize, "%.*s", (int)(unknownsize - 1u), e->valuestring);
                    return 0;
                }
                if (n >= max) {
                    *overflow = true;
                    return 0;
                }
                out[n++] = (uint8_t)key;
            }
        }
        return n;
    }
    if (!cJSON_IsString(j) || j->valuestring == NULL)
        return 0;
    /* ONE STRING, SPLIT HERE. Copied first because the words are NUL-terminated in place and the
       cJSON tree is the caller's; a parser that edits what it was handed is a parser that works
       once. A word too long for the buffer is a word that is not a key, which is what the clip
       makes it. */
    char buf[(IOTDATA_NODE_CONTROL_KEY_NAME_MAX + 1u) * IOTDATA_NODE_CONTROL_KEYS_MAX];
    (void)snprintf(buf, sizeof(buf), "%s", j->valuestring);
    for (char *at = buf; *at != '\0';) {
        while (*at == ',' || *at == ' ' || *at == '\t')
            at++;
        if (*at == '\0')
            break;
        char *const word = at;
        while (*at != '\0' && *at != ',' && *at != ' ' && *at != '\t')
            at++;
        if (*at != '\0')
            *at++ = '\0';
        const int key = iotdata_node_tlv_key_from_name(subject, word);
        if (key < 0) {
            (void)snprintf(unknown, unknownsize, "%.*s", (int)(unknownsize - 1u), word);
            return 0;
        }
        if (n >= max) {
            *overflow = true;
            return 0;
        }
        out[n++] = (uint8_t)key;
    }
    return n;
}

static inline const iotdata_node_control_command_t *iotdata_node_control_encode_json(const cJSON *const root, iotdata_node_control_args_t *const args) {
    if (root == NULL || args == NULL)
        return NULL;
    /* ZEROED AND DEFAULTED FIRST, exactly as iotdata_node_control_from_argv does it. This used to
       be total by ENUMERATION -- every field was assigned unconditionally, so the caller's struct
       never showed through -- and that held right up until a field arrived that is only set when
       the request mentions it. Then an omitted `name` left whatever the caller's stack held, and
       the two media built different bytes from the same command. Zeroing makes the property
       structural instead of a thing to remember with every field added. */
    *args = (iotdata_node_control_args_t){ 0 };
    args->scope_filter = IOTDATA_NODE_CONTROL_NODE_FILTERS_SCOPE_ALL;
    args->content_expiry_m = (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE;
    /* absent target means BROADCAST -- "this command, to whoever hears it" -- while an absent
       station means none, because a mesh command with no subject has nothing to act on */
    args->targets_count = _iotdata_node_control_json_targets(cJSON_GetObjectItem(root, "target"), args->targets, IOTDATA_NODE_CONTROL_TARGETS_MAX, &args->targets_overflow);
    args->target = args->targets[0];
    args->station = _iotdata_node_control_json_station(cJSON_GetObjectItem(root, "station"), 0);
    const char *const scope = _iotdata_node_control_json_str(root, "scope");
    args->scope_status = iotdata_node_control_scope_status(scope);
    args->scope_filter = iotdata_node_control_scope_filter(scope);
    args->scope_content = iotdata_node_content_scope_from_name(scope);
    args->scope_config = iotdata_node_config_scope_from_name(scope);
    /* A SCOPE WORD NO SUBJECT CLAIMS IS NAMED, NOT IGNORED. This path cannot gate on a validator
     * the way the console does -- the subject is not known until the command is resolved below, and
     * one word is offered to all four resolvers so whichever recognises it wins. Every one of those
     * four is LENIENT by design (`config_scope_from_name` answers ALL for anything, and
     * `content_scope_from_name` answers ITEMS), which is sound only while something checks that the
     * word was a word at all. Nothing did. So `{"cmd":"stat","scope":"sideways"}` set
     * scope_status = 0 = no scope = the DEFAULT three groups, and `{"cmd":"cont","scope":"wobble"}`
     * quietly asked for the items scope -- which is precisely what content_scope_is_valid's own
     * comment in iotdata_node.h warns about, for the console it was written for.
     * CLAIMED BY ANY OF THE FOUR IS ENOUGH HERE: a word belonging to the WRONG subject (`stat
     * written`) is a narrower, separate question and is deliberately not addressed by this check. */
    if (scope != NULL && scope[0] != '\0' && !_iotdata_node_control_is_scope_status(scope) && !_iotdata_node_control_is_scope_filter(scope) && !iotdata_node_content_scope_is_valid(scope) && !iotdata_node_config_scope_is_name(scope))
        (void)snprintf(args->scope_unknown, sizeof(args->scope_unknown), "%.*s", (int)(sizeof(args->scope_unknown) - 1u), scope);
    args->configs_count = _iotdata_node_control_json_configs(cJSON_GetObjectItem(root, "rows"), args->configs, IOTDATA_NODE_CONTROL_CONFIGS_MAX, &args->configs_overflow);
    args->action = iotdata_node_control_action(_iotdata_node_control_json_str(root, "action"));
    /* A content id, or a LIST of them for the one command that takes a set (§15) -- `content` is
       simply the first, exactly as `target` is the first of `targets`. */
    args->contents_count = _iotdata_node_control_json_contents(cJSON_GetObjectItem(root, "content"), args->contents, IOTDATA_NODE_CONTROL_CONTENTS_MAX, &args->contents_overflow);
    args->content = args->contents[0];
    /* A MANIFEST's fields BY NAME, which is the medium that wants them that way -- a console types
       them positionally because four optional words in a row is still readable, and a request
       written by a program should not have to count commas. Each keeps the console's default when
       absent, so the two media describe the same offer. */
    const char *const jname = _iotdata_node_control_json_str(root, "name");
    if (jname != NULL)
        (void)snprintf(args->content_name, sizeof(args->content_name), "%s", jname);
    const cJSON *const jexp = cJSON_GetObjectItem(root, "expiry");
    if (cJSON_IsString(jexp) && jexp->valuestring != NULL && strcmp(jexp->valuestring, "indefinite") != 0)
        args->content_expiry_m = (uint16_t)strtoul(jexp->valuestring, NULL, 10);
    else if (cJSON_IsNumber(jexp) && jexp->valuedouble >= 0.0 && jexp->valuedouble <= 65535.0)
        args->content_expiry_m = (uint16_t)jexp->valuedouble;
    const cJSON *const jenc = cJSON_GetObjectItem(root, "encoding");
    if (cJSON_IsString(jenc) && jenc->valuestring != NULL)
        args->content_encoding = (uint8_t)strtoul(jenc->valuestring, NULL, 16);
    else if (cJSON_IsNumber(jenc) && jenc->valuedouble >= 0.0 && jenc->valuedouble <= 255.0)
        args->content_encoding = (uint8_t)jenc->valuedouble;
    const cJSON *const jsig = cJSON_GetObjectItem(root, "sig");
    if (cJSON_IsString(jsig) && jsig->valuestring != NULL)
        args->content_sig = iotdata_node_control_content(jsig->valuestring);
    else if (cJSON_IsNumber(jsig) && jsig->valuedouble >= 0.0 && jsig->valuedouble <= 16777215.0)
        args->content_sig = (uint32_t)jsig->valuedouble;
    /* THE COMMAND IS FOUND BEFORE THE LAST ARGUMENT RATHER THAN AS THE RETURN, because the key
       selection cannot be read without it -- see _iotdata_node_control_json_keys. Everything above
       is read without knowing the command, which is what the `scope` member's three assignments
       are: this is the first argument whose vocabulary belongs to the subject. */
    const iotdata_node_control_command_t *const c = iotdata_node_control_find(_iotdata_node_control_json_str(root, "cmd"));
    args->keys_count = _iotdata_node_control_json_keys(cJSON_GetObjectItem(root, "keys"), c, args->keys, (uint8_t)IOTDATA_NODE_CONTROL_KEYS_MAX, &args->keys_overflow, args->keys_unknown, sizeof(args->keys_unknown));
    return c;
}

#endif /* !IOTDATA_NO_JSON */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONTROL_H */
