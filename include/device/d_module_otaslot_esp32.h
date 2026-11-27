#ifndef D_MODULE_OTASLOT_ESP32_H
#define D_MODULE_OTASLOT_ESP32_H

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// d_module_ota_slot_esp32.h - the other app partition, and sha256. The device half of the two seams
// iotdata_node_content_ota_apply.h defines, and the ONLY code in the update path that cannot run on
// a host.
//
// It is deliberately this small. Everything that decides anything -- which bundles to take, what to
// do when a write fails, how many attempts a bundle gets before it is poison -- is in the consumer
// and is driven by a host suite with scripted versions of both of these. What is left here is four
// esp_ota_* calls and three mbedtls ones, and the reason to keep it down to that is that this is
// the file a mistake in cannot be caught before a flash.
//
// ------------------------------------------------------------------------------------------------------------------------
// end() AND activate() ARE TWO CALLS BECAUSE THEY ARE TWO DECISIONS
//
// esp_ota_end() finalises the write and VERIFIES the image -- the magic byte, the segment table,
// the appended sha256 -- and changes nothing about what the node boots. esp_ota_set_boot_partition()
// is the irreversible one: after it, the next reset runs code this node has never executed.
//
// Splitting them is what lets the consumer write its attempt counter in between, and that ordering
// is the whole safety argument: an attempt that is activated before it is recorded is an attempt
// that can repeat for ever. See THE ATTEMPT COUNTER in the consumer.
//
// A HANDLE IS NOT LEFT OPEN. esp_ota_begin() allocates and erases; abandoning one leaks the
// allocation and leaves the partition half-erased, and the consumer calls abort() on every failure
// path for exactly that reason. The flag here is what makes a second abort harmless.
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <string.h>
#include <assert.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wredundant-decls"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "psa/crypto.h"
#pragma GCC diagnostic pop

#include "d_module_otaslot.h"

// ------------------------------------------------------------------------------------------------------------------------

const char *__tag_device_otaslot = "device-otaslot";

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

typedef struct {
    ota_slot_t _ota_slot;
    esp_ota_handle_t handle;
    const esp_partition_t *part;
    bool open;
} ota_slot_esp32_t;

// ------------------------------------------------------------------------------------------------------------------------

static inline bool _ota_slot_esp32_begin(void *const ctx, const uint32_t size) {
    assert(ctx);
    ota_slot_esp32_t *const s = (ota_slot_esp32_t *)ctx;
    if (s->open)
        (void)esp_ota_abort(s->handle); /* nothing should get here twice, but a leak is worse */
    s->open = false;
    if (!(s->part = esp_ota_get_next_update_partition(NULL))) {
        ESP_LOGE(__tag_device_otaslot, "begin: no update partition -- this build has no second slot");
        return false;
    }
    if (size > s->part->size) {
        ESP_LOGE(__tag_device_otaslot, "begin: %" PRIu32 " bytes will not fit %s (%" PRIu32 ")", size, s->part->label, (uint32_t)s->part->size);
        return false;
    }
    const esp_err_t err = esp_ota_begin(s->part, (size_t)size, &s->handle);
    if (err != ESP_OK) {
        ESP_LOGE(__tag_device_otaslot, "begin: %s on %s: %s", "esp_ota_begin", s->part->label, esp_err_to_name(err));
        return false;
    }
    s->open = true;
    ESP_LOGI(__tag_device_otaslot, "begin: %s at 0x%06" PRIx32 ", %" PRIu32 " bytes", s->part->label, (uint32_t)s->part->address, size);
    return true;
}

// ------------------------------------------------------------------------------------------------------------------------

static inline int _ota_slot_esp32_write(void *const ctx, const void *const buf, const size_t len) {
    assert(ctx);
    ota_slot_esp32_t *const s = (ota_slot_esp32_t *)ctx;
    if (s->open && buf) {
        const esp_err_t err = esp_ota_write(s->handle, buf, len);
        if (err != ESP_OK) {
            ESP_LOGE(__tag_device_otaslot, "write: %u bytes: %s", (unsigned)len, esp_err_to_name(err));
            return -1;
        }
        return (int)len;
    }
    return -1;
}

// ------------------------------------------------------------------------------------------------------------------------

/* Finalises and VERIFIES, and boots nothing. A failure here is the image being malformed -- the
   wrong magic, a bad appended hash */
static inline bool _ota_slot_esp32_end(void *const ctx) {
    assert(ctx);
    ota_slot_esp32_t *const s = (ota_slot_esp32_t *)ctx;
    if (s->open) {
        const esp_err_t err = esp_ota_end(s->handle);
        s->open = false; /* esp_ota_end consumes the handle whether it succeeded or not */
        if (err != ESP_OK) {
            ESP_LOGE(__tag_device_otaslot, "end: %s%s", esp_err_to_name(err), (err == ESP_ERR_OTA_VALIDATE_FAILED) ? " -- the written image is not a valid app" : "");
            return false;
        }
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------------------

/* THE IRREVERSIBLE ONE. The next reset runs the new image, and the only things standing between a
   bad image and a dead node are the bootloader's rollback and the consumer's attempt counter */
static inline bool _ota_slot_esp32_activate(void *const ctx) {
    assert(ctx);
    ota_slot_esp32_t *const s = (ota_slot_esp32_t *)ctx;
    if (s->part) {
        const esp_err_t err = esp_ota_set_boot_partition(s->part);
        if (err == ESP_OK) {
            ESP_LOGW(__tag_device_otaslot, "activate: next boot is %s -- on probation until it confirms itself", s->part->label);
            return true;
        } else
            ESP_LOGE(__tag_device_otaslot, "activate: %s: %s", s->part->label, esp_err_to_name(err));
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------------------

/* WHAT ACTUALLY LANDED, read back from the flash rather than remembered from the stream.
 *
 * esp_partition_get_sha256 is exactly the right call and it is worth saying why: for an app
 * partition it reads the appended digest, RECOMPUTES sha256 over image_len - 32, and refuses with
 * ESP_ERR_IMAGE_INVALID if the two disagree (bootloader_common_get_sha256_of_partition). So the
 * number it returns is a verified digest of the raw image -- not a value taken on trust from bytes
 * that could themselves be the corruption -- and it is the same definition ota-stage records. */
/* THE IMAGE WE ARE RUNNING, at an arbitrary offset, for a delta to patch against.
 *
 * THE RUNNING PARTITION AND NOT THE SLOT'S, which is the whole reason a delta works at all: the
 * base is what this node is executing, and we read it while writing the other partition. Reading
 * the partition we are running from is safe -- it is memory-mapped for execution and
 * esp_partition_read goes through the same cache -- and it is the only copy of the base there is.
 *
 * WHAT IT RETURNS IS THE .bin AS THE BUNDLER SAW IT, including esptool's appended 32 bytes of
 * sha256: the partition holds the file verbatim, and hdiffi computed the patch against that same
 * file. Trimming the tail here would shift every offset past the end of the image and the patch
 * would reconstruct garbage from the first copy instruction that reached it. */

static inline bool _ota_slot_esp32_read_base(__attribute__((unused)) void *const ctx, const uint32_t at, void *const buf, const size_t len) {
    assert(ctx);
    const esp_partition_t *const running = esp_ota_get_running_partition();
    if (running && buf)
        if ((uint64_t)at + (uint64_t)len <= (uint64_t)running->size)
            return esp_partition_read(running, (size_t)at, buf, len) == ESP_OK;
    return false;
}

static inline bool _ota_slot_esp32_digest(void *const ctx, uint8_t *const out, const size_t outlen) {
    assert(ctx);
    ota_slot_esp32_t *const s = (ota_slot_esp32_t *)ctx;
    if (s->part && out) {
        uint8_t full[32];
        const esp_err_t err = esp_partition_get_sha256(s->part, full);
        if (err == ESP_OK) {
            memset(out, 0, outlen);
            memcpy(out, full, (outlen < sizeof(full)) ? outlen : sizeof(full));
            return true;
        } else
            ESP_LOGE(__tag_device_otaslot, "digest: %s on %s: %s", "esp_partition_get_sha256", s->part->label, esp_err_to_name(err));
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------------------

static inline void _ota_slot_esp32_abort(void *const ctx) {
    assert(ctx);
    ota_slot_esp32_t *const s = (ota_slot_esp32_t *)ctx;
    if (s->open) {
        (void)esp_ota_abort(s->handle);
        s->open = false;
        ESP_LOGW(__tag_device_otaslot, "abort: the write was abandoned -- what boots is unchanged");
    }
}

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

static inline const ota_slot_t *ota_slot_esp32_init(ota_slot_esp32_t *const s) {
    assert(s);
    *s = (ota_slot_esp32_t){ 0 };
    s->_ota_slot = (const ota_slot_t){
        .ctx = s,
        .begin = _ota_slot_esp32_begin,
        .write = _ota_slot_esp32_write,
        .end = _ota_slot_esp32_end,
        .activate = _ota_slot_esp32_activate,
        .abort = _ota_slot_esp32_abort,
        .digest = _ota_slot_esp32_digest,
        .read_base = _ota_slot_esp32_read_base,
    };
    return &s->_ota_slot;
}

// ------------------------------------------------------------------------------------------------------------------------

static inline uint32_t ota_slot_esp32_bootloader(void) {
    esp_bootloader_desc_t bl;
    return (esp_ota_get_bootloader_description(NULL, &bl) == ESP_OK) ? bl.version : 0u;
}

static inline uint32_t ota_slot_esp32_size(void) {
    const esp_partition_t *const next = esp_ota_get_next_update_partition(NULL);
    return next ? (uint32_t)next->size : 0u;
}

// ------------------------------------------------------------------------------------------------------------------------

static inline bool ota_slot_esp32_running_digest(uint8_t *const out, const size_t outlen) {
    const esp_partition_t *const running = esp_ota_get_running_partition();
    if (running && out) {
        uint8_t full[32];
        if (esp_partition_get_sha256(running, full) == ESP_OK) {
            memset(out, 0, outlen);
            memcpy(out, full, (outlen < sizeof(full)) ? outlen : sizeof(full));
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------------------
// THE HASH, WHICH IS PSA AND NOT mbedtls_sha256_*
//
// IDF 6.1 moved mbedtls onto TF-PSA-Crypto, and `mbedtls/sha256.h` went with it -- it exists, under
// mbedtls/private/, which is the maintainers saying not to include it. The supported API is PSA's,
// which is also what esp_ota_ops.c itself now hashes with (ota_calc_partition_bin_sha). So this
// uses psa_hash_setup/update/finish, and the only cost of the move is that the operation has to be
// aborted rather than freed when it is abandoned.
// ------------------------------------------------------------------------------------------------------------------------

typedef struct {
    ota_hash_t _ota_hash;
    psa_hash_operation_t op;
    bool open;
} ota_hash_esp32_t;

// ------------------------------------------------------------------------------------------------------------------------

static inline void _ota_hash_esp32_begin(void *const ctx) {
    assert(ctx);
    ota_hash_esp32_t *const h = (ota_hash_esp32_t *)ctx;
    if (h->open)
        (void)psa_hash_abort(&h->op); /* a previous run that was never finished */
    h->op = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
    h->open = (psa_hash_setup(&h->op, PSA_ALG_SHA_256) == PSA_SUCCESS);
    if (!h->open)
        ESP_LOGE(__tag_device_otaslot, "hash: psa_hash_setup failed -- a payload hash cannot be checked");
}

// ------------------------------------------------------------------------------------------------------------------------

static inline void _ota_hash_esp32_update(void *const ctx, const void *const buf, const size_t len) {
    assert(ctx);
    ota_hash_esp32_t *const h = (ota_hash_esp32_t *)ctx;
    if (buf && len > 0) {
        if (h->open && psa_hash_update(&h->op, (const uint8_t *)buf, len) != PSA_SUCCESS) {
            (void)psa_hash_abort(&h->op);
            h->open = false;
        }
    }
}

// ------------------------------------------------------------------------------------------------------------------------

/* TRUNCATED TO WHAT THE HEADER CARRIES: the format keeps 16 bytes of the digest and not 32 -- see
   WHY 16-BYTE HASHES in iotdata_node_content_ota.h -- so the full digest is computed and its first
   half is what gets compared.
 *
 * A HASH THAT FAILED COMES BACK AS ZEROES, which the consumer will compare against the header and
 * refuse. That is the right way round: a digest that could not be computed must not be allowed to
 * pass as a digest that matched. */
static inline void _ota_hash_esp32_final(void *const ctx, uint8_t *const out, const size_t outlen) {
    assert(ctx);
    ota_hash_esp32_t *const h = (ota_hash_esp32_t *)ctx;
    if (out) {
        memset(out, 0, outlen);
        if (h->open) {
            size_t got = 0u;
            uint8_t full[32];
            const psa_status_t st = psa_hash_finish(&h->op, full, sizeof(full), &got);
            h->open = false;
            if (st != PSA_SUCCESS || got == 0u)
                ESP_LOGE(__tag_device_otaslot, "hash: psa_hash_finish failed");
            else
                memcpy(out, full, (outlen < got) ? outlen : got);
        }
    }
}

// ------------------------------------------------------------------------------------------------------------------------

static inline const ota_hash_t *ota_hash_esp32_init(ota_hash_esp32_t *const h) {
    assert(h);
    *h = (ota_hash_esp32_t){ 0 };
    h->_ota_hash = (const ota_hash_t){
        .ctx = h,
        .begin = _ota_hash_esp32_begin,
        .update = _ota_hash_esp32_update,
        .final = _ota_hash_esp32_final,
    };
    return &h->_ota_hash;
}

// ------------------------------------------------------------------------------------------------------------------------
// THE NEUTRAL NAMES, which are how iotdata_node_otaupdate.h reaches this implementation without
// knowing which platform it is. Every backend of these seams declares the same three spellings --
// an instance type and an init -- and the application decides which backend by which d_ module it
// includes. That keeps the platform choice where it belongs (one include in an app) instead of
// inside a framework header behind an #ifdef.
// ------------------------------------------------------------------------------------------------------------------------

typedef ota_slot_esp32_t ota_slot_impl_t;
typedef ota_hash_esp32_t ota_hash_impl_t;
#define ota_slot_impl_init           ota_slot_esp32_init
#define ota_hash_impl_init           ota_hash_esp32_init
#define ota_slot_impl_size           ota_slot_esp32_size
#define ota_slot_impl_bootloader     ota_slot_esp32_bootloader
#define ota_slot_impl_running_digest ota_slot_esp32_running_digest
#define OTA_SLOT_IMPL_PRESENT        1

// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#endif /* D_MODULE_OTASLOT_ESP32_H */
