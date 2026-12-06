#ifndef IOTDATA_NODE_CONFIG_MQTT_H
#define IOTDATA_NODE_CONFIG_MQTT_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_config_mqtt.h - CONFIG rows for bridging to an MQTT broker.
//
// A SUBSYSTEM, NOT A ROLE, and emphatically not "the gateway block".
//
// Talking to a broker is something a node either does or does not do, and it says nothing about
// what the node is. A gateway bridges telemetry to one. So does a CONSOLE in the iotdata-machine
// system, which is not a gateway by any reading and has no radio in the argument at all. And a
// gateway with no mesh, hearing a handful of sensors directly, publishes exactly the same way as
// one at the root of a tree.
//
// So this cannot live inside the mesh header, which splits by ROLE WITHIN MESHING (any
// participant, a relay, the root) -- a different axis from what a node is FOR -- and it cannot be
// bundled with ddup under a "gateway" heading either. A box that bridges MQTT and dedups nothing
// should not compile in, or report, rows it will never read. Composing per subsystem is what keeps
// a CONFIG report a description of THIS node rather than of its product category.
//
//     #include "iotdata_node_config.h"            // the types
//     #include "iotdata_node_config_mqtt.h"       // this block
//     #define IOTDATA_NODE_CONFIG_ENTRIES(X)
//         X(...this app's own...)
//         IOTDATA_NODE_CONFIG_ENTRIES_MQTT(X)
//     #include "iotdata_node_config.h"            // expand
//
// 0x080-0x08F, and never reused. The low realms are the SHARED ones: an id there means the same
// thing on every box in the fleet, which is what lets one name->id map fragment serve all of them
// and what makes a hex dump readable. An application's own settings stay in its own high realm.
//
// LOCAL, ALMOST THROUGHOUT. A broker URL, a client id, a TLS switch and a topic prefix are things
// whose value is either meaningless to a manager on the radio or has no business travelling over
// one -- and a node talked into publishing somewhere else is a node you have lost. The two
// reconnect delays are not in that category: they are timing, they are readable, and an operator
// may legitimately want to slow a node that is hammering a broker.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_MQTT_CLIENT
#define IOTDATA_NODE_CONFIG_MQTT_CLIENT "iotdata"
#endif
#ifndef IOTDATA_NODE_CONFIG_MQTT_SERVER
#define IOTDATA_NODE_CONFIG_MQTT_SERVER "mqtt://localhost"
#endif
#ifndef IOTDATA_NODE_CONFIG_MQTT_TOPIC_PREFIX
#define IOTDATA_NODE_CONFIG_MQTT_TOPIC_PREFIX "iotdata"
#endif
#ifndef IOTDATA_NODE_CONFIG_MQTT_TLS_INSECURE
#define IOTDATA_NODE_CONFIG_MQTT_TLS_INSECURE false
#endif
#ifndef IOTDATA_NODE_CONFIG_MQTT_RECONNECT_DELAY_S
#define IOTDATA_NODE_CONFIG_MQTT_RECONNECT_DELAY_S 5u
#endif
#ifndef IOTDATA_NODE_CONFIG_MQTT_RECONNECT_DELAY_S_MAX
#define IOTDATA_NODE_CONFIG_MQTT_RECONNECT_DELAY_S_MAX 60u
#endif
#ifndef IOTDATA_NODE_CONFIG_MQTT_DEBUG
#define IOTDATA_NODE_CONFIG_MQTT_DEBUG false
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_MQTT_SERVER_MAX
#define IOTDATA_NODE_CONFIG_MQTT_SERVER_MAX 191
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

static bool iotdata_node_config_mqtt_reconnect_delay_ok(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u);
static bool iotdata_node_config_mqtt_reconnect_delay_max_ok(const iotdata_node_config_row_t *row, const iotdata_node_config_value_t *v, const struct iotdata_node_config_update *u);

#ifndef IOTDATA_NODE_CONFIG_MQTT_NOTIFY
static inline bool iotdata_node_config_mqtt_changed(__attribute__((unused)) const iotdata_node_config_row_t *const row, __attribute__((unused)) const iotdata_node_config_value_t *const was,
                                                    __attribute__((unused)) const iotdata_node_config_info_t *const info) {
    return false;
}
#define IOTDATA_NODE_CONFIG_MQTT_NOTIFY iotdata_node_config_mqtt_changed
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CFGID_MQTT_CLIENT                0x38
#define IOTDATA_NODE_CFGID_MQTT_SERVER                0x39
#define IOTDATA_NODE_CFGID_MQTT_TLS_INSECURE          0x3A
#define IOTDATA_NODE_CFGID_MQTT_RECONNECT_DELAY_S     0x3B
#define IOTDATA_NODE_CFGID_MQTT_RECONNECT_DELAY_S_MAX 0x3C
#define IOTDATA_NODE_CFGID_MQTT_TOPIC_PREFIX          0x3D
#define IOTDATA_NODE_CFGID_MQTT_DEBUG                 0x3E

#define IOTDATA_NODE_CONFIG_ENTRIES_MQTT(X) \
    X(MQTT_CLIENT, IOTDATA_NODE_CFGID_MQTT_CLIENT, STRING, 1, 63, IOTDATA_NODE_CONFIG_MQTT_CLIENT, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_MQTT_NOTIFY, "client id to use with the broker") \
    X(MQTT_SERVER, IOTDATA_NODE_CFGID_MQTT_SERVER, STRING, 1, IOTDATA_NODE_CONFIG_MQTT_SERVER_MAX, IOTDATA_NODE_CONFIG_MQTT_SERVER, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_MQTT_NOTIFY, "broker URL") \
    X(MQTT_TLS_INSECURE, IOTDATA_NODE_CFGID_MQTT_TLS_INSECURE, BOOL, 0, 1, IOTDATA_NODE_CONFIG_MQTT_TLS_INSECURE, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_MQTT_NOTIFY, \
      "broker certificate verification skipping (testing, not deployment)") \
    X(MQTT_RECONNECT_DELAY_S, IOTDATA_NODE_CFGID_MQTT_RECONNECT_DELAY_S, U16, 1, 3600, IOTDATA_NODE_CONFIG_MQTT_RECONNECT_DELAY_S, IOTDATA_NODE_CONFIG_FLAG_NONE, iotdata_node_config_mqtt_reconnect_delay_ok, \
      IOTDATA_NODE_CONFIG_MQTT_NOTIFY, "broker reconnection delay (first attempt)") \
    X(MQTT_RECONNECT_DELAY_S_MAX, IOTDATA_NODE_CFGID_MQTT_RECONNECT_DELAY_S_MAX, U16, 1, 3600, IOTDATA_NODE_CONFIG_MQTT_RECONNECT_DELAY_S_MAX, IOTDATA_NODE_CONFIG_FLAG_NONE, iotdata_node_config_mqtt_reconnect_delay_max_ok, \
      IOTDATA_NODE_CONFIG_MQTT_NOTIFY, "broker reconnection ceiling (after multiple attempts)") \
    X(MQTT_TOPIC_PREFIX, IOTDATA_NODE_CFGID_MQTT_TOPIC_PREFIX, STRING, 1, 63, IOTDATA_NODE_CONFIG_MQTT_TOPIC_PREFIX, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_MQTT_NOTIFY, "topic prefix for all published messages") \
    X(MQTT_DEBUG, IOTDATA_NODE_CFGID_MQTT_DEBUG, BOOL, 0, 1, IOTDATA_NODE_CONFIG_MQTT_DEBUG, IOTDATA_NODE_CONFIG_FLAG_LOCAL, NULL, IOTDATA_NODE_CONFIG_MQTT_NOTIFY, "debug: log all broker interaction")

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_MQTT_H */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#if defined(IOTDATA_NODE_CONFIG_EXPANDED) && !defined(IOTDATA_NODE_CONFIG_MQTT_APPLIED)
#define IOTDATA_NODE_CONFIG_MQTT_APPLIED

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static bool iotdata_node_config_mqtt_reconnect_delay_ok(__attribute__((unused)) const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v, const struct iotdata_node_config_update *const u) {
    iotdata_node_config_value_t mx;
    return iotdata_node_config_update_peek(u, IOTDATA_NODE_CFGID_MQTT_RECONNECT_DELAY_S_MAX, &mx) && v->u <= mx.u;
}
static bool iotdata_node_config_mqtt_reconnect_delay_max_ok(__attribute__((unused)) const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v, const struct iotdata_node_config_update *const u) {
    iotdata_node_config_value_t mn;
    return iotdata_node_config_update_peek(u, IOTDATA_NODE_CFGID_MQTT_RECONNECT_DELAY_S, &mn) && v->u >= mn.u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_EXPANDED && !IOTDATA_NODE_CONFIG_MQTT_APPLIED */
