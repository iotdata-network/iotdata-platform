#ifndef IOTDATA_NODE_STATE_H
#define IOTDATA_NODE_STATE_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_state.h - what a node has to remember across a restart, as opposed to what it can
// be told (CONFIG) or asked (STATUS).
//
// Because it will drift otherwise: state is read and written by the firmware ONLY. Never by an
// operator, never over the air, never rendered. So it needs no names, no validators, no adapters
// and no wire format -- it is native bytes.
//
// MODULES REGISTER THEIR OWN BLOCKS and keep their own memory:
//
//     static _RTC_DATA_STRUCT my_persist_t my_persist;   /* survives deep sleep by itself */
//     iotdata_node_state_insert(s, MY_TAG, MY_VERSION, &my_persist, sizeof(my_persist), &MY_DEFAULTS);
//
// so nothing owns a central struct that every module has to edit, and RTC placement stays a
// per-module decision. The store holds pointers and serialises on demand.
//
// A block is found on reload by its tag, so adding or removing a module does not corrupt the
// others: unknown tags are skipped, missing ones defaulted, the rest restored. Ordering would
// make every firmware change a migration. A tag whose block changed size is defaulted rather
// than restored, because a struct whose layout moved cannot be partly trusted.
//
// AND SOMETIMES DEFAULTING IS TOO EXPENSIVE, which is what an UPGRADE FUNCTION is for. Defaulting a
// block is the right answer when everything in it can be re-derived; it is the wrong answer when one
// field in it cost somebody a trip to a roof. A module may therefore register an upgrade function
// (iotdata_node_state_insert_upgrade), which the loader calls when the TAG matches and the VERSION is
// OLDER than this build's. It is handed the stored bytes and a block already filled with this
// build's defaults, and its whole job is to carry across the few fields worth carrying:
//
//     defaults are in place  ->  upgrade(new, stored)  ->  the block is "upgraded", not "restored"
//
// THE RULES, because each one is a way to get this wrong:
//
//   OLDER ONLY. A stored version NEWER than ours is defaulted and the function is not called: those
//   bytes were written by a build we know nothing about, so there is no layout to read them through.
//
//   A VERSION MATCH WITH A SIZE MISMATCH IS NOT AN UPGRADE EITHER. The version says the meaning did
//   not change, so the size says somebody changed the struct and forgot to bump. Reading that
//   through either layout is a guess; it defaults, as it always did.
//
//   ONLY FIELDS AT A PINNED OFFSET CAN BE CARRIED. The function gets bytes and a length, not a
//   struct -- there IS no old struct, which is the point: the old layout may have been a different
//   shape entirely. So a field is recoverable only if its offset is the same in every version that
//   might be on the device, and the way to have that is a static assertion on the offset rather than
//   a hope. Everything else in the block defaults.
//
//   WHAT COMES ACROSS IS STILL CHECKED. These are bytes off a flash part, read through an assumption
//   about a build that is no longer here. An upgrade that cannot satisfy itself a value is plausible
//   should leave the default alone: a wrong station is not better than a defaulted one.
//
//   AND THE IMAGE IS REWRITTEN. An upgrade marks the store dirty, so the tick replaces the old record
//   with one in the current shape. Until it does the upgrade simply happens again, which is why the
//   function must be idempotent -- it is not a one-shot migration step.
//
//   iotdata_node_state_touch()  write-behind. The tick persists it later. For counters, cursors and
//                          anything where coming back a little stale is merely lossy.
//   iotdata_node_state_flush()  write-through, now. For anything where coming back BEHIND is unsafe.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <assert.h>

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_STATE_BLOCKS_MAX
#define IOTDATA_NODE_STATE_BLOCKS_MAX 8
#endif
#ifndef IOTDATA_NODE_STATE_BYTES_MAX
/* The serialised image: every block plus its record headers.
   RAISED FROM 512 when the settings block went from 150 bytes to 292 -- a report table of RULES
   rather than of rows. One settings block plus a sequence plus a node's content and OTA records
   was close to 512 and two settings blocks did not fit at all, which a host test discovered by
   failing rather than by being told. A 1KB static buffer is nothing on either platform this runs
   on, and the alternative is a store that silently refuses every write. Ask
   iotdata_node_state_fits() once at startup and the question stops being silent either way.

   RAISED AGAIN, FROM 1024, when the OFFERS TABLE became state (2026-12-12). That block is ~604
   bytes on its own -- eight descriptions, each a packed MANIFEST value plus the two continuous-clock
   stamps that let an age survive a sleep -- and it had to join a store already holding settings, a
   sequence and an OTA record. It is the largest single block in the store and likely to stay so,
   because it is the only one that is a TABLE rather than a record.

   WHY IT HAD TO BE IN HERE AT ALL: a heard offer has no bytes yet, so it cannot live in a sidecar
   beside them, and the table is plain RAM -- which a deep sleep wipes. A sensor in the field
   therefore forgot every offer about once a minute and could never be told to fetch one. See THE
   WHOLE TABLE, ACROSS A RESTART in iotdata_node_content_manifest.h. */
#define IOTDATA_NODE_STATE_BYTES_MAX 2048
#endif
#ifndef IOTDATA_NODE_STATE_SAVE_MS
#define IOTDATA_NODE_STATE_SAVE_MS 60000u /* how often the tick may write, when anything is dirty */
#endif
#ifndef IOTDATA_NODE_STATE_KEY
#define IOTDATA_NODE_STATE_KEY "state"
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_STATE_MAGIC   0x53544131UL /* "STA1" */
#define IOTDATA_NODE_STATE_VERSION 1u

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* CARRY WHAT IS WORTH CARRYING out of an older version of this block, into one that already holds
   this build's defaults. `old` points into the load buffer and is valid only for the call, so
   anything wanted must be copied now. Returns true if anything was carried across -- false is not a
   failure, it is "there was nothing here I could use", and the block then stands at its defaults.
   Must be idempotent: it runs on every boot until the image has been rewritten. */
typedef bool (*iotdata_node_state_upgrade_fn)(void *data, uint16_t size, const void *old, uint16_t old_size, uint16_t old_version);

typedef struct {
    uint32_t tag;
    uint16_t version; /* bumped by the module when the MEANING of its bytes changes */
    void *data;
    uint16_t size;
    const void *defaults;                  /* NULL: zero-fill                                        */
    iotdata_node_state_upgrade_fn upgrade; /* NULL: an older version defaults, as it always did       */
    bool restored;                         /* came back from the store, rather than being defaulted   */
    bool upgraded;                         /* defaulted, then fields carried over from an older one   */
} iotdata_node_state_block_t;

typedef struct {
    datastore_t *ds;
    const char *key;
    iotdata_node_state_block_t block[IOTDATA_NODE_STATE_BLOCKS_MAX];
    uint8_t count;
    bool dirty;
    bool loaded;
    uint32_t save_ms, save_last_ms;
    uint32_t stat_saved, stat_failed, stat_restored, stat_defaulted, stat_upgraded;
    uint8_t _buffer[IOTDATA_NODE_STATE_BYTES_MAX];
} iotdata_node_state_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_state_init(iotdata_node_state_t *const s, datastore_t *const ds, const char *const key) {
    assert(s);
    *s = (iotdata_node_state_t){ 0 };
    s->ds = ds;
    s->key = key ? key : IOTDATA_NODE_STATE_KEY;
    s->save_ms = IOTDATA_NODE_STATE_SAVE_MS;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Register a block, which must happen BEFORE iotdata_node_state_load() */
static inline bool iotdata_node_state_insert_upgrade(iotdata_node_state_t *const s, const uint32_t tag, const uint16_t version, void *const data, const size_t size, const void *const defaults, const iotdata_node_state_upgrade_fn upgrade) {
    assert(s);
    if (data && size > 0 && size <= IOTDATA_NODE_STATE_BYTES_MAX && s->count < IOTDATA_NODE_STATE_BLOCKS_MAX && !s->loaded) {
        for (uint8_t i = 0; i < s->count; i++)
            if (s->block[i].tag == tag)
                return false; /* a duplicate tag would make the restore ambiguous */
        s->block[s->count++] = (iotdata_node_state_block_t){ .tag = tag, .version = version, .data = data, .size = (uint16_t)size, .defaults = defaults, .upgrade = upgrade, .restored = false, .upgraded = false };
        return true;
    }
    return false;
}

/* The ordinary registration: no upgrade path, so an older version of this block defaults. Most
   blocks are counters and cursors and want exactly that. */
static inline bool iotdata_node_state_insert(iotdata_node_state_t *const s, const uint32_t tag, const uint16_t version, void *const data, const size_t size, const void *const defaults) {
    return iotdata_node_state_insert_upgrade(s, tag, version, data, size, defaults, NULL);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void _iotdata_node_state_default(iotdata_node_state_block_t *const b) {
    assert(b);
    if (b->defaults)
        memcpy(b->data, b->defaults, b->size);
    else
        memset(b->data, 0, b->size);
    b->restored = b->upgraded = false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_state_load(iotdata_node_state_t *const s) {
    assert(s);
    s->loaded = true;
    for (uint8_t i = 0; i < s->count; i++)
        _iotdata_node_state_default(&s->block[i]);
    if (s->ds) {
        uint8_t *const buf = s->_buffer;
        const size_t buflen = sizeof(s->_buffer);
        size_t len = 0;
        if (datastore_read(s->ds, s->key, buf, buflen, &len) || len < 8u) {
            if (((uint32_t)buf[0] << 24 | (uint32_t)buf[1] << 16 | (uint32_t)buf[2] << 8 | buf[3]) == IOTDATA_NODE_STATE_MAGIC && buf[4] == IOTDATA_NODE_STATE_VERSION) {
                size_t at = 8;
                while (at + 8u <= len) {
                    const uint32_t tag = (uint32_t)buf[at] << 24 | (uint32_t)buf[at + 1] << 16 | (uint32_t)buf[at + 2] << 8 | buf[at + 3];
                    const uint16_t version = (uint16_t)((uint16_t)buf[at + 4] << 8 | buf[at + 5]);
                    const uint16_t size = (uint16_t)((uint16_t)buf[at + 6] << 8 | buf[at + 7]);
                    at += 8u;
                    if (at + size > len)
                        break; /* truncated image: what has been read stands, the rest defaults */
                    for (uint8_t i = 0; i < s->count; i++) {
                        iotdata_node_state_block_t *const b = &s->block[i];
                        if (b->tag != tag)
                            continue;
                        if (b->version == version && b->size == size) {
                            memcpy(b->data, &buf[at], size);
                            b->restored = true;
                            s->stat_restored++;
                        } else if (b->upgrade != NULL && version < b->version) {
                            /* OLDER, AND SOMEBODY ASKED TO BE TOLD. The block already holds this
                               build's defaults (the loop above), so the function is adding to a
                               valid block rather than filling an empty one -- which is what lets it
                               carry one field and ignore the rest. A size change is not consulted:
                               the old shape is whatever it was, and only the function knows which
                               part of it it can still read.
                               NOT for a NEWER stored version -- unreadable by construction -- and
                               not for an equal version with a different size, which says the struct
                               moved without a bump and is a build mistake, not a migration. */
                            if (b->upgrade(b->data, b->size, &buf[at], size, version)) {
                                b->upgraded = true;
                                s->stat_upgraded++;
                                /* The image still holds the OLD record. Mark dirty so the tick
                                   rewrites it in this build's shape; until then the upgrade runs
                                   again on every boot, which is why it must be idempotent. */
                                s->dirty = true;
                            }
                        }
                        break; /* tags are unique (see insert), so this was the only candidate */
                    }
                    at += size;
                }
                for (uint8_t i = 0; i < s->count; i++)
                    if (!s->block[i].restored && !s->block[i].upgraded)
                        s->stat_defaulted++;
                return s->stat_restored > 0 || s->stat_upgraded > 0;
            }
        }
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_state_flush(iotdata_node_state_t *const s) {
    assert(s);
    if (s->ds) {
        uint8_t *const buf = s->_buffer;
        const size_t buflen = sizeof(s->_buffer);
        buf[0] = (uint8_t)(IOTDATA_NODE_STATE_MAGIC >> 24);
        buf[1] = (uint8_t)(IOTDATA_NODE_STATE_MAGIC >> 16);
        buf[2] = (uint8_t)(IOTDATA_NODE_STATE_MAGIC >> 8);
        buf[3] = (uint8_t)(IOTDATA_NODE_STATE_MAGIC & 0xFFu);
        buf[4] = (uint8_t)IOTDATA_NODE_STATE_VERSION;
        buf[5] = s->count;
        buf[6] = buf[7] = 0;
        size_t at = 8;
        for (uint8_t i = 0; i < s->count; i++) {
            const iotdata_node_state_block_t *const b = &s->block[i];
            if (at + 8u + b->size > buflen) {
                s->stat_failed++;
                return false; /* the image does not fit: refuse rather than write a partial one */
            }
            buf[at] = (uint8_t)(b->tag >> 24);
            buf[at + 1] = (uint8_t)(b->tag >> 16);
            buf[at + 2] = (uint8_t)(b->tag >> 8);
            buf[at + 3] = (uint8_t)(b->tag & 0xFFu);
            buf[at + 4] = (uint8_t)(b->version >> 8);
            buf[at + 5] = (uint8_t)(b->version & 0xFFu);
            buf[at + 6] = (uint8_t)(b->size >> 8);
            buf[at + 7] = (uint8_t)(b->size & 0xFFu);
            at += 8u;
            memcpy(&buf[at], b->data, b->size);
            at += b->size;
        }
        if (datastore_write(s->ds, s->key, buf, at)) {
            s->dirty = false;
            s->stat_saved++;
            return true;
        } else
            s->stat_failed++;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_state_touch(iotdata_node_state_t *const s) {
    assert(s);
    s->dirty = true;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_state_tick(iotdata_node_state_t *const s, const uint32_t now_ms) {
    assert(s);
    if (s->dirty)
        if (s->save_last_ms == 0u || (uint32_t)(now_ms - s->save_last_ms) >= s->save_ms) {
            s->save_last_ms = now_ms;
            return iotdata_node_state_flush(s);
        }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// WILL THIS NODE EVER PERSIST? -- and the point is that it can be asked BEFORE the answer is no.
//
// A store whose registered blocks do not fit IOTDATA_NODE_STATE_BYTES_MAX is not a store at all:
// flush() refuses to write a partial image, which is right, counts it in stat_failed and returns
// false. But tick()'s false means "nothing dirty", "too soon" and "refused" alike, so a caller
// cannot tell, and nothing in this tree read stat_failed. A simulator spent its life not persisting
// anything -- eight stations' settings against a 512-byte ceiling -- and the only symptom was
// settings and sequence numbers that did not survive a restart.
//
// So: the size is a FACT available as soon as the last block has registered, and nothing may
// register after the load (see iotdata_node_state_load). Ask fits() there and a silent runtime
// failure becomes a startup complaint -- which is the whole difference, since the counter only
// moves once something has already been lost.
//
// NO LOGGING HERE, as in every node header: the facts and a formatter, and the caller picks the
// level. See iotdata_node_firmware_str() and iotdata_node_version_str() for the same shape.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* The serialised image this store would write: the header, plus each block and its record header.
   The same arithmetic flush() walks, which is why it is written once and used by both. */
static inline size_t iotdata_node_state_bytes(const iotdata_node_state_t *const s) {
    assert(s);
    size_t at = 8u;
    for (uint8_t i = 0; i < s->count; i++)
        at += 8u + (size_t)s->block[i].size;
    return at;
}

static inline bool iotdata_node_state_fits(const iotdata_node_state_t *const s) {
    assert(s);
    return iotdata_node_state_bytes(s) <= (size_t)IOTDATA_NODE_STATE_BYTES_MAX;
}

/* One line, for wherever the application already reports what it is. `failed` is the count of
   refused writes and says the image did not fit; it is called out in words because a number nobody
   reads is how this went unnoticed in the first place. */
static inline const char *iotdata_node_state_str(const iotdata_node_state_t *const s, char *const buf, const size_t size) {
    assert(s);
    if (buf && size > 0) {
        buf[0] = '\0';
        (void)snprintf(buf, size, "blocks=%u/%u bytes=%u/%u restored=%u defaulted=%u upgraded=%u saved=%u failed=%u%s", (unsigned)s->count, (unsigned)IOTDATA_NODE_STATE_BLOCKS_MAX, (unsigned)iotdata_node_state_bytes(s),
                       (unsigned)IOTDATA_NODE_STATE_BYTES_MAX, (unsigned)s->stat_restored, (unsigned)s->stat_defaulted, (unsigned)s->stat_upgraded, (unsigned)s->stat_saved, (unsigned)s->stat_failed,
                       iotdata_node_state_fits(s) ? "" : " -- DOES NOT FIT, THIS NODE PERSISTS NOTHING");
        return buf;
    }
    return "";
}

/* RAISED FROM 128 when `upgraded` joined the line: with the does-not-fit warning on the end the
   realistic worst case was already inside a dozen characters of the old ceiling, and the part that
   would have been truncated is the warning -- the one thing on the line nobody can afford to lose. */
#define IOTDATA_NODE_STATE_STR_MAX 160

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_STATE_H */
