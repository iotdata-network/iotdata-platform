#ifndef IOTDATA_NODE_SENSOR_MASK_H
#define IOTDATA_NODE_SENSOR_MASK_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_sensor_mask.h - which sensor groups a node reads, and which it is allowed to send.
//
// PROMOTED FROM relay/main/app_sensors_mask.h ON 2026-12-07, when a second application needed the
// same bits. It was always a CONTRACT rather than relay code: a manager sends a byte over a radio
// link and this decides what that byte asks for. Two applications now read it -- the relay's
// MEASURE and the sensor's -- and two copies of a bit assignment is how a renumbering gets through
// a suite that restates the bits it is checking.
//
// IT DEPENDS ON NOTHING: two integer headers, four constants and two pure functions. The rounds
// that follow it need an I2C bus, two drivers and an ESP32, so neither application's sensor code
// can be compiled on a host at all -- and this is the one part of it that an operator can get
// wrong from the far side of a radio link, so it is the part that must be host-testable.
//
// A GROUP, NOT A DEVICE, and the rename is the substance of the promotion. The relay's version
// named the chips (BME280, LTR390) because the relay reads chips. The sensor's CONFIG row names
// what goes on the WIRE, and the wire has no chips in it -- it has the variant's field bundles,
// ENVIRONMENT (temperature, pressure, humidity) and SOLAR (irradiance, ultraviolet). On this
// hardware each chip feeds exactly one bundle, so the bits coincide; the names now say the thing
// that is true on both sides rather than the thing that was true on one.
//
// WHY A BUNDLE AND NOT A FIELD, since this is the question the design started from: a variant map
// gives a SLOT to a field, and iotdata_variant_weather_station.h's variant 0 gives slots to
// ENVIRONMENT and SOLAR -- composite fields, `parts="temperature pressure humidity"`. The presence
// bytes are per SLOT, so a frame can omit a whole bundle and cannot omit one member of one. Finer
// granularity is possible and it means changing the variant map, which relays the slot layout of
// every weather_station frame in existence. Not for a configuration knob.
//
// See relay/main/app_control.h and sensor_lora_esp32/main/app.c for the two commands,
// iotdata_node_config_sensor.h for the standing policy row, and
// iotdata-testing/platform/node/test_13_control.sh and test_16_sensor.sh for the same decisions
// asserted over the air on both device classes.
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <stdbool.h>
#include <stdint.h>

/* WHICH SENSOR GROUPS A ROUND READS, as a bit per group. A cadence reads everything its policy
   allows; an operator asking for an instantaneous reading may name a subset, which is what makes
   the command worth having rather than a bare "measure now" -- reading a BME280 is three bus
   transactions and a wake, and a site diagnosing one sensor should not have to pay for the other. */
#define IOTDATA_NODE_SENSOR_MASK_ENVIRONMENT 0x01u /* temperature, pressure, humidity */
#define IOTDATA_NODE_SENSOR_MASK_SOLAR       0x02u /* irradiance and UV index          */
#define IOTDATA_NODE_SENSOR_MASK_ALL         (IOTDATA_NODE_SENSOR_MASK_ENVIRONMENT | IOTDATA_NODE_SENSOR_MASK_SOLAR)
#define IOTDATA_NODE_SENSOR_MASK_KNOWN       IOTDATA_NODE_SENSOR_MASK_ALL

/* -------------------------------------------------------------------------------------------------
 * TWO MASKS, AND THEY ARE NOT THE SAME KIND OF THING. This is the distinction the whole header
 * exists to keep straight, and it was the one real design decision (2026-12-07):
 *
 *   THE POLICY is a CONFIG row. It is standing, persisted, and says what this node may put on the
 *   air at all -- a deployment decision, made once, by somebody weighing air time against what the
 *   site is for. It CANNOT BE ZERO: its row's range starts at 1, because a node you can silence
 *   with one byte over a radio link is a node you can lose, and the way back needs it awake and
 *   still reporting enough for you to notice it is not.
 *
 *   THE REQUEST is a CONTROL value. It is instantaneous, carried in one command, and says what to
 *   read THIS time. Zero means ALL, because the frame an operator sends with no argument is the
 *   common case and "everything the policy allows" is the only reading of a bare "measure" that
 *   needs no further words.
 *
 * SO ZERO MEANS OPPOSITE THINGS ON THE TWO AXES -- "never" on one and "whatever you have" on the
 * other -- which is exactly why they are separate parameters of one function and not one argument
 * used twice. The asymmetry is deliberate and the range check on the row is what enforces half of
 * it.
 *
 * THEY COMPOSE BY AND: a request cannot exceed the policy. An operator cannot put a bundle on the
 * air that a deployment decision turned off, which is what makes the row a policy rather than a
 * default. The alternative -- a request that overrides -- was considered and rejected: it leaves
 * the row unable to bound anything, and it leaves no refusal to report, because every request
 * would succeed.
 * ------------------------------------------------------------------------------------------------- */

/* WHAT A REQUEST ASKS FOR, given what the policy allows and what is fitted. Returns false when
 * there is nothing to do, in which case neither want_* is set -- and false is a REFUSAL for the
 * caller to report, not an empty success: the command had an argument and did nothing with any of
 * it, so an operator who sent the wrong bit hears about it instead of reading the next cadence
 * frame as a reply.
 *
 * AN UNKNOWN BIT IS DROPPED rather than refused, as long as something is left: the mask names
 * groups, and a manager that knows of a group this build does not is asking for something that was
 * never here. What it DID read comes back in the frame, which is the answer either way. A request
 * naming ONLY unknown or disallowed groups is the refusal.
 *
 * `policy` OF ZERO IS TREATED AS ALL, which is not a contradiction of the rule above: a zero can
 * only arrive here from a caller that has no policy row at all (the relay, which reads its
 * groups unconditionally), never from a row whose range forbids it. A node WITH a policy passes
 * its real value; a node without passes 0 and gets the old behaviour exactly. */
static inline bool iotdata_node_sensor_mask_resolve(const uint8_t request, const uint8_t policy, const bool have_environment, const bool have_solar, bool *const want_environment, bool *const want_solar) {
    *want_environment = false;
    *want_solar = false;
    if (!have_environment && !have_solar)
        return false; /* nothing fitted: no mask can ask for anything */
    const uint8_t allowed = (policy == 0u) ? (uint8_t)IOTDATA_NODE_SENSOR_MASK_ALL : (uint8_t)(policy & IOTDATA_NODE_SENSOR_MASK_KNOWN);
    const uint8_t asked = (request == 0u) ? (uint8_t)IOTDATA_NODE_SENSOR_MASK_ALL : (uint8_t)(request & IOTDATA_NODE_SENSOR_MASK_KNOWN);
    const uint8_t mask = (uint8_t)(asked & allowed);
    if (mask == 0u)
        return false; /* only unknown groups, or only groups the policy disallows */
    *want_environment = (mask & IOTDATA_NODE_SENSOR_MASK_ENVIRONMENT) != 0u;
    *want_solar = (mask & IOTDATA_NODE_SENSOR_MASK_SOLAR) != 0u;
    /* AND NOTHING IS PROMISED ABOUT WHAT IS FITTED. A bit naming a group whose device is absent is
       not an error -- there was nothing to read, which the frame's absent bundle already says. The
       two have_* arguments only decide the "nothing at all" case above, which is a different fact
       about the node rather than about the mask. */
    return true;
}

/* WHETHER A BUNDLE MAY GO ON THE AIR AT ALL, for the cadence path -- which asks no question and
   carries no request, so the policy is the whole of the answer. Separate from the resolve above
   because a cadence is not a command: there is nobody to refuse, and a policy that excludes a
   bundle is not an error on any path. */
static inline bool iotdata_node_sensor_mask_permits(const uint8_t policy, const uint8_t group) {
    const uint8_t allowed = (policy == 0u) ? (uint8_t)IOTDATA_NODE_SENSOR_MASK_ALL : (uint8_t)(policy & IOTDATA_NODE_SENSOR_MASK_KNOWN);
    return (allowed & group) != 0u;
}

#endif /* IOTDATA_NODE_SENSOR_MASK_H */
