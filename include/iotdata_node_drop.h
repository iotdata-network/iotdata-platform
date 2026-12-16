#ifndef IOTDATA_NODE_DROP_H
#define IOTDATA_NODE_DROP_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_drop.h - THROW A CONTENT EXCHANGE AWAY ON PURPOSE, so that a test can cause the loss
// it wants to test the recovery from.
//
// WHY AN INSTRUMENT AND NOT A WAIT. The bench has a residual frame loss of around 8%, which is
// plenty to make a suite flaky and nowhere near enough to make one DELIBERATE: a test that wants to
// know what happens when the second of four CHUNKS frames is lost cannot get there by trying until
// it happens. Worse, a suite that waits for natural loss and then passes has proved nothing about
// recovery -- it has proved that no loss occurred. So the loss has to be caused, aimed, and
// COUNTED. (Matt, 2026-12-11: "lets make sure the different edge/failure modes are tested ...
// including lossiness", in the shape of `diag send`.)
//
// WHAT IT DROPS, STATED PLAINLY BECAUSE THE NAME OVERSTATES IT: a CONTENT TLV's value, not a frame.
// The hook is the seam where `iotdata_content_header_decode()` has already handed the application
// the sub-kind, the attempt tag and the content id, so a rule can be aimed in protocol terms with
// no byte offsets and no second copy of the decoder. A real lost frame takes everything in it; this
// takes the content conversation and leaves the rest of the frame alone.
//
// FOR THE TRANSFER SUITES THE DIFFERENCE IS NIL -- a CHUNKS answer is a content-only frame -- and
// for a piggybacked RANGES ask it is the MORE precise instrument, because it separates the loss of
// the ask from the loss of the cycle frame that carried it. Where the difference would matter is a
// test about the frame layer itself, and that test should not be using this.
//
// RAM ONLY, AND GONE ON RESTART. These are a rare transient mechanism (Matt, 2026-12-11) and
// nothing persists them. That is a safety property and not a simplification: a node left silently
// discarding content after a suite was killed by an outer timeout is exactly the P.16 poisoning
// that has cost whole runs, and the one state a reboot must not preserve.
//
// EVERY RULE COUNTS ITS OWN DROPS, which is the part a suite must assert. A rule that never matched
// is indistinguishable from a system that recovered perfectly -- the loss is the premise of the
// test, so an unverified premise makes the conclusion worthless. This is P.11 in the form it is
// most likely to take here, which is why `dropped` sits beside `seen` and both are reported.
//
// A FILE-STATIC TABLE, FOLLOWING iotdata_node_diagnostics.h AND NOT THE CONTEXT-POINTER CONTRACT.
// The rest of the node layer takes its state as a first argument; the diagnostics facilities take
// theirs as module statics, because the console reaches them from a different file in the same
// translation unit and threading a pointer through the console's dispatch would buy nothing. This
// is one of those, and it is one of those for the same reason: a host test gets its own copy.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* FOUR IS THE SIZE, and it is a judgement about what a test needs rather than about memory. One
   rule covers "lose this chunk"; two cover "lose it in both directions"; four leaves room to lose
   an ask and an answer and still be watching something else. A sweep that wants more than four at
   once is describing a lossy link rather than a failure mode, and a probability knob would be the
   honest way to ask for that. */
#ifndef IOTDATA_NODE_DROP_RULES_MAX
#define IOTDATA_NODE_DROP_RULES_MAX 4
#endif

/* WHICH WAY. A mask rather than an enum, because `txrx` is a real and common thing to want -- the
   same rule aimed at both halves of one exchange -- and the alternative is two rules that have to
   be kept in step by hand. */
#define IOTDATA_NODE_DROP_RX          0x1u
#define IOTDATA_NODE_DROP_TX          0x2u

/* WHICH MATCH TO TAKE, and the three are not interchangeable:
 *
 *   FIRST n   the first n matches. "lose the opening exchange" -- what a recovery test wants.
 *   NTH n     only the nth. "lose frame 2 of 4", which is the case that exposes LOSS AMPLIFICATION
 *             under sequential assembly: frames 3 and 4 then arrive perfectly and are discarded for
 *             not landing on the high-water mark, so a bigger burst is riskier and not just slower.
 *   EVERY n   every nth, for ever. A steady-state lossy link, for a test about whether a transfer
 *             finishes at all rather than about one recovery.
 */
#define IOTDATA_NODE_DROP_SEL_FIRST   0u
#define IOTDATA_NODE_DROP_SEL_NTH     1u
#define IOTDATA_NODE_DROP_SEL_EVERY   2u

/* AND WHAT A FIRING RULE DOES, which is not a variation on one idea but two opposite faults:
 *
 *   DISCARD   the value never existed. The requester waits, re-asks, and recovers -- or does not.
 *   CORRUPT   the value arrives, parses, lands on the high-water mark and ASSEMBLES. Nothing is
 *             lost and nothing is late; the object simply fails its checksum at commit.
 *
 * WHY CORRUPT EXISTS AT ALL (I.59, built 2026-12-16). The store verifies crc64 at commit, destroys
 * the scratch on a mismatch, and returns `EVENT_INSERT_FAILED` -- and that path had no test of any
 * kind, on any class, because nothing in the fleet could provoke it. `diag drop` could throw a
 * value away, and a thrown-away value never reaches the commit. The whole corruption surface was
 * therefore reachable only by accident: it happened once, on 2026-12-12, destroyed a 5 KB object
 * assembled over eleven minutes, and cost an hour of reverse-engineering an absence. The coverage
 * matrix has carried `ERR_CHECKSUM -- NOT PROVOKABLE` since, and this is what unparks it.
 *
 * ONE BIT, AND THAT IS A GUARANTEE RATHER THAN A SAMPLE. A crc is linear, so any single-bit error
 * in a value shorter than the generator is certain to be detected -- there is no flip this can make
 * that the checksum might forgive. A test built on it therefore has no flake in it, which a
 * randomised mangle would, and P.62 is this list's standing argument about randomised tests that
 * reliably miss the interesting case.
 *
 * DISCARD WINS WHERE BOTH ARE ARMED, because a value that never arrived cannot also be wrong. A
 * caller asks `_should()` first and only reaches `_corrupt()` for a value it is going to use.
 */
#define IOTDATA_NODE_DROP_ACT_DISCARD 0u
#define IOTDATA_NODE_DROP_ACT_CORRUPT 1u

/* NO KIND, NO ID AND NO CHUNK ALL MEAN "ANY", and each has a value that cannot be a real one: a
   content sub-kind is four bits so 0xFF is none of them, §4 makes id 0 unassignable, and a chunk
   index is unsigned on the wire so -1 is not one. Using an impossible value rather than a separate
   `has_*` flag keeps a rule one comparison per field -- and means a zeroed table is not a table of
   rules that match everything, which would be the dangerous way round. */
#define IOTDATA_NODE_DROP_KIND_ANY    0xFFu
#define IOTDATA_NODE_DROP_CHUNK_ANY   (-1)

typedef struct {
    bool armed;
    uint8_t dir;   /* RX | TX */
    uint8_t kind;  /* a content sub-kind, or KIND_ANY */
    uint32_t id;   /* a content id, or 0 for any */
    int32_t chunk; /* a chunk index this value must cover, or CHUNK_ANY */
    uint8_t sel;   /* FIRST | NTH | EVERY */
    uint8_t act;   /* DISCARD | CORRUPT */
    uint16_t n;    /* the selector's count */
    /* `seen` COUNTS WHAT THIS RULE COULD HAVE ACTED ON, which for a CORRUPT rule excludes a value
       carrying no payload (a header-only CHUNKS is I.56's NAK, and there is nothing in it to
       mangle but the header, which would be a different fault wearing this one's name). Counting
       those as seen would make the field mean two things depending on the action. */
    uint32_t seen;    /* values that matched the rule's shape, acted on or not */
    uint32_t dropped; /* values this rule threw away, or mangled -- `_str` says which it was */
} iotdata_node_drop_rule_t;

static iotdata_node_drop_rule_t _iotdata_node_drop_rules[IOTDATA_NODE_DROP_RULES_MAX];

static inline void iotdata_node_drop_clear(void) {
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++)
        _iotdata_node_drop_rules[i] = (iotdata_node_drop_rule_t){ 0 };
}

/* IS ANYTHING ARMED AT ALL -- the early out that makes this free when it is off, which is the
   normal state on every node in the field. A caller puts this first so that the hook costs one
   load and a branch rather than a header decode per content value. */
static inline bool iotdata_node_drop_armed(void) {
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++)
        if (_iotdata_node_drop_rules[i].armed)
            return true;
    return false;
}

/* Add a rule. Returns its index, or -1 if the table is full or the request is nonsense. */
static inline int iotdata_node_drop_add(const uint8_t dir, const uint8_t kind, const uint32_t id, const int32_t chunk, const uint8_t sel, const uint16_t n, const uint8_t act) {
    if ((dir & (IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX)) == 0u)
        return -1;
    if (sel > IOTDATA_NODE_DROP_SEL_EVERY)
        return -1;
    /* THE ACTION IS STATED AND NOT DEFAULTED, for the same reason `any` must be typed at the door
       below: a caller that has not said which fault it wants is a caller that has not decided. */
    if (act > IOTDATA_NODE_DROP_ACT_CORRUPT)
        return -1;
    /* A COUNT OF ZERO IS REFUSED RATHER THAN READ AS "ALL", because every reading of it is a guess:
       `first 0` is nothing, `nth 0` is no frame, `every 0` is a division. A rule that cannot be
       obeyed must not be accepted, or a test would arm it and wait. */
    if (n == 0u)
        return -1;
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++)
        if (!_iotdata_node_drop_rules[i].armed) {
            _iotdata_node_drop_rules[i] = (iotdata_node_drop_rule_t){ .armed = true, .dir = (uint8_t)(dir & (IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX)), .kind = kind, .id = id, .chunk = chunk, .sel = sel, .act = act, .n = n };
            return (int)i;
        }
    return -1;
}

/* DOES THIS VALUE COVER THAT CHUNK -- asked of the runs a CHUNKS value carries, or the ranges a
   RANGES value asks for, because those are the two that name chunks at all.
 *
 * IT IS THE WHOLE POINT OF THE `chunk` FIELD: "test that a specific chunk did not get received and
 * that a certain kind of recovery followed" (Matt) needs the loss aimed at a chunk, not at a frame
 * -- a frame carries a RUN, and which run lands in which frame depends on the window the holder
 * had. Aiming at the chunk makes the test say what it means regardless.
 *
 * A MANIFEST NAMES NO CHUNKS, so a rule with a chunk constraint never matches one. That is correct
 * rather than a gap: such a rule is asking about the byte conversation. */
static inline bool _iotdata_node_drop_covers(const uint8_t kind, const uint8_t *const val, const size_t vlen, const int32_t chunk) {
    if (chunk == IOTDATA_NODE_DROP_CHUNK_ANY)
        return true;
    if (chunk < 0)
        return false;
    const uint32_t want = (uint32_t)chunk;
    if (kind == IOTDATA_CONTENT_CHUNKS) {
        size_t cursor = 0;
        uint16_t start = 0u;
        uint8_t count = 0u;
        while (iotdata_content_chunks_next(val, vlen, &cursor, &start, &count, NULL))
            if (want >= (uint32_t)start && want < (uint32_t)start + (uint32_t)count)
                return true;
        return false;
    }
    if (kind == IOTDATA_CONTENT_RANGES) {
        const size_t ranges = iotdata_content_ranges_count(vlen);
        for (size_t i = 0; i < ranges; i++) {
            iotdata_content_range_t r;
            if (iotdata_content_ranges_get(val, vlen, i, &r) && want >= (uint32_t)r.start && want < (uint32_t)r.start + (uint32_t)r.count)
                return true;
        }
        return false;
    }
    return false;
}

/* DOES A RULE OF THIS ACTION FIRE ON THIS VALUE -- the shared half of both hooks below. The aiming
 * (direction, sub-kind, id, chunk) and the selector and the counting are identical whatever the
 * rule then does to the value, and a second copy of all that would be a copy that drifts: see the
 * note further down about why the vocabulary itself had to move down here for exactly that reason.
 *
 * `seen` IS BUMPED FOR EVERY MATCH AND `dropped` ONLY FOR THE ONES TAKEN, which is what makes `nth`
 * mean what it says: the selector counts MATCHES, not frames in general, so "the 2nd CHUNKS value
 * for this id" is a stable description of a moment however much other traffic is about.
 *
 * EVERY ARMED RULE OF THE ASKED-FOR ACTION IS CONSULTED EVEN AFTER ONE HAS MATCHED, so that `seen`
 * is honest on all of them -- a rule that was about to fire on the next frame should not be shown
 * as never having seen this one. The decision is the OR of them, and the loop does not stop early
 * for that reason. A rule of the OTHER action is skipped before it is counted, so the two walks
 * cannot inflate each other's figures. */
static inline bool _iotdata_node_drop_fires(const uint8_t dir, const uint8_t *const val, const size_t vlen, const uint8_t act) {
    if (val == NULL || vlen == 0u || !iotdata_node_drop_armed())
        return false;
    uint8_t kind = 0u, tag = 0u;
    uint32_t id = 0u;
    if (!iotdata_content_header_decode(val, vlen, &kind, &tag, &id))
        return false;
    bool drop = false;
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++) {
        iotdata_node_drop_rule_t *const r = &_iotdata_node_drop_rules[i];
        if (!r->armed || (r->dir & dir) == 0u)
            continue;
        if (r->kind != (uint8_t)IOTDATA_NODE_DROP_KIND_ANY && r->kind != kind)
            continue;
        if (r->id != 0u && r->id != id)
            continue;
        if (r->act != act)
            continue;
        if (!_iotdata_node_drop_covers(kind, val, vlen, r->chunk))
            continue;
        r->seen++;
        bool take = false;
        switch (r->sel) {
        case IOTDATA_NODE_DROP_SEL_NTH:
            take = (r->seen == (uint32_t)r->n);
            break;
        case IOTDATA_NODE_DROP_SEL_EVERY:
            take = ((r->seen % (uint32_t)r->n) == 0u);
            break;
        case IOTDATA_NODE_DROP_SEL_FIRST:
        default:
            take = (r->dropped < (uint32_t)r->n);
            break;
        }
        if (take) {
            r->dropped++;
            drop = true;
        }
    }
    return drop;
}

/* SHOULD THIS CONTENT VALUE BE THROWN AWAY? `dir` is RX or TX, one of them, from the hook that is
   asking. True means the caller must behave exactly as if the value had never existed -- and that
   sentence is why this stayed a bool with one meaning when CORRUPT arrived: every caller in the
   fleet reads it as "stop here", and widening it into a three-way verdict would have made each of
   those call sites quietly wrong in the new case rather than loudly. */
static inline bool iotdata_node_drop_should(const uint8_t dir, const uint8_t *const val, const size_t vlen) {
    return _iotdata_node_drop_fires(dir, val, vlen, (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD);
}

/* MANGLE THIS CONTENT VALUE IN PLACE, so that it arrives whole, parses, assembles, and fails its
 * checksum at commit. True means a byte was changed; the caller then sends or accepts the value
 * EXACTLY AS IT WOULD HAVE, which is the entire point -- the fault under test is one that no
 * counter and no log line on the path can see, and an instrument that announced itself in the data
 * path would not be staging it.
 *
 * THE LAST BYTE, AND IT IS A PAYLOAD BYTE BY CONSTRUCTION. `iotdata_content_chunks_valid()`
 * requires a CHUNKS value to end exactly on a run boundary, and a run is a 3-byte descriptor
 * followed by whole 32-byte chunks -- so the final byte of any valid CHUNKS value is content, never
 * structure. The value therefore still decodes, still names the same chunks, and still lands on the
 * requester's high-water mark: `skipped` stays 0, every counter stays healthy, and the only thing
 * wrong with the object is the object.
 *
 * A HEADER-ONLY VALUE IS LEFT ALONE AND NOT COUNTED. There is nothing in it but the header, and
 * mangling that would mis-route the value or change its id -- a different fault entirely, and one
 * that would arrive wearing this one's name. The case is real rather than theoretical: an empty
 * CHUNKS value is I.56's NAK.
 *
 * NOT `const`, OBVIOUSLY, AND THAT IS WHY THIS IS A TX-SIDE INSTRUMENT. A receiver is handed a
 * pointer into a frame buffer it does not own; a holder is handed the answer it has just built in
 * its own array. So the hook goes where the bytes are the caller's to change, which is also the
 * more faithful staging: the requester stays wholly innocent, and the object it assembles is the
 * object it was sent. */
static inline bool iotdata_node_drop_corrupt(const uint8_t dir, uint8_t *const buf, const size_t len) {
    if (buf == NULL || len <= (size_t)IOTDATA_CONTENT_HEADER_SIZE)
        return false;
    if (!_iotdata_node_drop_fires(dir, buf, len, (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT))
        return false;
    buf[len - 1u] ^= 0x01u;
    return true;
}

/* ONE RULE AS A LINE, for the console. The counts are the reason this exists: a reader needs to see
   that a rule has FIRED and not merely that it is there. */
static inline const char *iotdata_node_drop_str(char *const out, const size_t size, const unsigned i) {
    if (out == NULL || size == 0u)
        return "";
    out[0] = '\0';
    if (i >= (unsigned)IOTDATA_NODE_DROP_RULES_MAX || !_iotdata_node_drop_rules[i].armed)
        return out;
    const iotdata_node_drop_rule_t *const r = &_iotdata_node_drop_rules[i];
    const char *const kind = (r->kind == (uint8_t)IOTDATA_NODE_DROP_KIND_ANY) ? "any"
                             : (r->kind == IOTDATA_CONTENT_MANIFEST)          ? "manifest"
                             : (r->kind == IOTDATA_CONTENT_RANGES)            ? "ranges"
                             : (r->kind == IOTDATA_CONTENT_CHUNKS)            ? "chunks"
                             : (r->kind == IOTDATA_CONTENT_INVENTORY)         ? "inventory"
                                                                              : "?";
    const char *const sel = (r->sel == IOTDATA_NODE_DROP_SEL_NTH) ? "nth" : (r->sel == IOTDATA_NODE_DROP_SEL_EVERY) ? "every" : "first";
    /* THE ACTION IS NAMED AND SO IS ITS COUNTER, because `dropped 3` under a corrupt rule would be
       the one lie this module cannot afford: the whole value of a corruption test is that nothing
       went missing, and a reader checking the premise must not be told that something did. */
    const char *const act = (r->act == IOTDATA_NODE_DROP_ACT_CORRUPT) ? " corrupt" : "";
    const char *const did = (r->act == IOTDATA_NODE_DROP_ACT_CORRUPT) ? "corrupted" : "dropped";
    /* PLAIN `snprintf` AND NOT THE PLATFORM'S `snprintf_inline`, which is the one dependency this
       header deliberately does not take: console_diagnostics.h can rely on an app having pulled
       that helper in first because an app is what includes it, but this module is also included by
       a host suite that has no platform utilities at all. Standard C costs nothing here. */
    char idbuf[16], chbuf[20];
    if (r->id != 0u)
        (void)snprintf(idbuf, sizeof(idbuf), " %06" PRIX32, r->id);
    else
        idbuf[0] = '\0';
    if (r->chunk != IOTDATA_NODE_DROP_CHUNK_ANY)
        (void)snprintf(chbuf, sizeof(chbuf), " chunk %" PRId32, r->chunk);
    else
        chbuf[0] = '\0';
    (void)snprintf(out, size, "[%u] %s%s%s%s %s%s %s %u -- seen %" PRIu32 ", %s %" PRIu32, i, ((r->dir & IOTDATA_NODE_DROP_RX) != 0u) ? "rx" : "", ((r->dir & IOTDATA_NODE_DROP_TX) != 0u) ? "tx" : "", idbuf, chbuf, kind, act, sel,
                   (unsigned)r->n, r->seen, did, r->dropped);
    return out;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE VOCABULARY, ONCE, FOR EVERY DOOR THAT HAS TO SPEAK IT
//
// WHY THE PARSE LIVES HERE AND NOT AT A CONSOLE. It was at one, in iotdata_node_console_diagnostics.h,
// and that was right while exactly one kind of node could be told to drop anything. Then the
// GATEWAY needed to, because it is the holder in every transfer the bench runs -- and "a holder
// that stops mid-answer" is unreachable without it -- and the gateway's console is stdin, which
// under a service manager nobody is typing at. Its door is MQTT.
//
// TWO DOORS IS THE MOMENT A VOCABULARY HAS TO MOVE DOWN. The alternative was a second parser on the
// gateway's control channel, and a second parser is not a copy of a parser: it is a copy that
// drifts, so `nth` means one thing at a relay's console and another over MQTT, and the suite that
// tells them apart is the one nobody writes. One function, two callers, and the words cannot
// disagree because there is only one place that knows them.
//
// IT ALSO UNPICKS AN ACCIDENT. The verb used to be guarded on IOTDATA_NODE_DIAGNOSTICS, so a build
// with the RECORDER compiled out had the drop module, the hooks, and no way to arm anything. The
// module never needed the recorder for anything; it was living in its file.
//
// AN EMITTER RATHER THAN A RETURN, for the reason the recorder's own console surface takes one: the
// answer is several lines on a good day, the caller owns the medium (a console line, an MQTT
// response, a test's buffer), and a module that formatted for one of them would be wrong for the
// others. The signature is deliberately identical to iotdata_node_diagnostics_emit_fn so that the
// console passes its own `say` straight through with no adapter.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE USAGE STRING, EXPORTED, because both doors show it and a help text that is copied is a help
   text that lies about one of them. */
#define IOTDATA_NODE_DROP_HELP "[<rx|tx|txrx> <manifest|ranges|chunks|inventory|any> [<id>] [chunk <n>] [corrupt] [first|nth|every <n>] | clear]"

typedef void (*iotdata_node_drop_say_fn)(const char *line);

/* ARM, SHOW OR FORGET, from words. `argv` is the words AFTER the verb -- the console hands over
 * `argv + 2` of `diag drop ...`, the gateway hands over what it split out of a JSON string -- so
 * this function never has to know what it is called or by whom.
 *
 * NO WORDS AT ALL SHOWS WHAT IS ARMED AND WHAT IT HAS DONE. The counts are the point: a rule that
 * never matched looks exactly like a system that recovered, so a suite has to be able to read
 * `dropped` and not merely trust that the rule was there. */
static inline void iotdata_node_drop_command(const int argc, char **const argv, const iotdata_node_drop_say_fn say) {
    if (say == NULL)
        return;
    char line[192];
    if (argc <= 0 || argv == NULL) {
        unsigned shown = 0;
        for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++) {
            const char *const str = iotdata_node_drop_str(line, sizeof(line), i);
            if (str[0] != '\0') {
                say(str);
                shown++;
            }
        }
        if (shown == 0u)
            say("diag drop: nothing armed -- " IOTDATA_NODE_DROP_HELP);
        return;
    }
    if (!strcmp(argv[0], "clear")) {
        iotdata_node_drop_clear();
        say("diag drop: cleared -- nothing is being dropped");
        return;
    }
    uint8_t dir = 0u;
    if (!strcmp(argv[0], "rx"))
        dir = IOTDATA_NODE_DROP_RX;
    else if (!strcmp(argv[0], "tx"))
        dir = IOTDATA_NODE_DROP_TX;
    else if (!strcmp(argv[0], "txrx") || !strcmp(argv[0], "rxtx"))
        dir = IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX;
    else {
        say("diag drop: first word is rx, tx or txrx");
        return;
    }
    /* THE KIND IS REQUIRED AND `any` MUST BE TYPED, rather than defaulting when it is left out. A
       rule that drops every content value in both directions is the most destructive thing this
       verb can arm, and it should not be what a half-finished command does. */
    uint8_t kind = (uint8_t)IOTDATA_NODE_DROP_KIND_ANY;
    if (argc < 2) {
        say("diag drop: say which -- manifest, ranges, chunks, inventory or any");
        return;
    }
    if (!strcmp(argv[1], "manifest"))
        kind = IOTDATA_CONTENT_MANIFEST;
    else if (!strcmp(argv[1], "ranges"))
        kind = IOTDATA_CONTENT_RANGES;
    else if (!strcmp(argv[1], "chunks"))
        kind = IOTDATA_CONTENT_CHUNKS;
    else if (!strcmp(argv[1], "inventory"))
        kind = IOTDATA_CONTENT_INVENTORY;
    else if (strcmp(argv[1], "any") != 0) {
        say("diag drop: say which -- manifest, ranges, chunks, inventory or any");
        return;
    }
    /* THE REST IS ORDER-FREE, because three optional arguments in a fixed order is a thing nobody
       remembers: a bare hex word is the content id, `chunk <n>` names a chunk the value must cover,
       and a selector word takes the count after it. */
    uint32_t id = 0u;
    int32_t chunk = IOTDATA_NODE_DROP_CHUNK_ANY;
    uint8_t sel = (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST;
    uint8_t act = (uint8_t)IOTDATA_NODE_DROP_ACT_DISCARD;
    unsigned long n = 1u;
    for (int i = 2; i < argc; i++) {
        /* `corrupt` TAKES NO NUMBER, which is why it is tested before the branch that refuses a
           keyword with nothing after it -- and it must be a keyword at all, or it would fall
           through to the bare-word branch and be refused as not-hex, which is the 2026-12-12 bug
           in its mirror image: there a word became an id, here a word would become an error. */
        if (strcmp(argv[i], "corrupt") == 0) {
            act = (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT;
            continue;
        }
        const bool is_chunk = (strcmp(argv[i], "chunk") == 0);
        const bool is_first = (strcmp(argv[i], "first") == 0);
        const bool is_nth = (strcmp(argv[i], "nth") == 0);
        const bool is_every = (strcmp(argv[i], "every") == 0);
        /* A WORD THAT TAKES A NUMBER AND HAS NONE IS REFUSED, not ignored (2026-12-12). It used to
         * fall through to the id branch below, and that is how a truncated command came to arm a
         * rule nobody asked for: `every` with its count cut off was read as a content id, because
         * `strtoul("every", NULL, 16)` is 0xE -- every character of the word is a hex digit. The
         * rule armed, said ARMED, and was aimed at object 0x00000E with the default selector. */
        if ((is_chunk || is_first || is_nth || is_every) && i + 1 >= argc) {
            (void)snprintf(line, sizeof(line), "diag drop: `%s` needs a number after it -- nothing armed", argv[i]);
            say(line);
            return;
        }
        if (is_chunk) {
            char *end = NULL;
            chunk = (int32_t)strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0') {
                (void)snprintf(line, sizeof(line), "diag drop: `chunk %s` is not a number -- nothing armed", argv[i]);
                say(line);
                return;
            }
        } else if (is_first || is_nth || is_every) {
            sel = is_nth ? (uint8_t)IOTDATA_NODE_DROP_SEL_NTH : (is_every ? (uint8_t)IOTDATA_NODE_DROP_SEL_EVERY : (uint8_t)IOTDATA_NODE_DROP_SEL_FIRST);
            char *end = NULL;
            n = strtoul(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0') {
                (void)snprintf(line, sizeof(line), "diag drop: `%s` is not a count -- nothing armed", argv[i]);
                say(line);
                return;
            }
        } else {
            /* A BARE WORD IS THE ID, AND IT IS HEX like every id a console prints -- but it has to
             * be WHOLLY hex, and that check is the whole lesson of the bug above: a misread word
             * must be a refusal and never a silently different rule. `strtoul` stops at the first
             * character it cannot use and reports success for what it got, so without the `end`
             * test every typo in this grammar becomes a plausible content id. */
            char *end = NULL;
            const unsigned long v = strtoul(argv[i], &end, 16);
            if (end == argv[i] || *end != '\0' || v > (unsigned long)IOTDATA_CONTENT_ID_MAX) {
                (void)snprintf(line, sizeof(line), "diag drop: `%s` is not a word here, nor a content id -- nothing armed", argv[i]);
                say(line);
                return;
            }
            id = (uint32_t)v;
        }
    }
    if (n == 0u || n > 0xFFFFu) {
        say("diag drop: the count is 1..65535 -- a count of zero is a rule that cannot fire");
        return;
    }
    const int at = iotdata_node_drop_add(dir, kind, id, chunk, sel, (uint16_t)n, act);
    if (at < 0) {
        (void)snprintf(line, sizeof(line), "diag drop: REFUSED -- the table holds %u and they are all armed (diag drop clear)", (unsigned)IOTDATA_NODE_DROP_RULES_MAX);
        say(line);
        return;
    }
    say(iotdata_node_drop_str(line, sizeof(line), (unsigned)at));
    /* SAID OUT LOUD, because this is the one verb that makes a healthy node look broken. Somebody
       debugging a transfer that will not finish needs the reason to be in the scrollback -- and the
       TWO FAULTS NEED DIFFERENT SENTENCES, because they present nothing alike: a discard looks like
       a radio problem and a corruption looks like a storage problem, and the wrong sentence sends a
       reader to the wrong half of the system. */
    if (act == (uint8_t)IOTDATA_NODE_DROP_ACT_CORRUPT)
        say("diag drop: ARMED TO CORRUPT -- content will arrive whole, assemble, and FAIL ITS CHECKSUM at commit. Nothing is lost and no counter will say so. Not persisted: a reboot or `diag drop clear` ends it");
    else
        say("diag drop: ARMED -- this node will now discard content it did receive. Not persisted: a reboot or `diag drop clear` ends it");
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_DROP_H */
